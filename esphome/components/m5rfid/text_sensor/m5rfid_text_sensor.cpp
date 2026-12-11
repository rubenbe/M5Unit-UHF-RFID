#include "m5rfid_text_sensor.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include <cinttypes>

namespace esphome {
namespace m5rfid {

static const char *const TAG = "m5rfid.text_sensor";

static const uint8_t TYPE_RESPONSE = 0x01;
static const uint8_t TYPE_NOTIFICATION = 0x02;

static const uint8_t CMD_MODULE_INFO = 0x03;
static const uint8_t CMD_GET_REGION = 0x08;
static const uint8_t CMD_SINGLE_POLL = 0x22;
static const uint8_t CMD_MULTI_POLL = 0x27;
static const uint8_t CMD_STOP_POLL = 0x28;
static const uint8_t CMD_ERROR = 0xFF;

static const uint8_t INFO_SOFTWARE_VERSION = 0x01;
static const uint8_t ERROR_NO_TAG = 0x15;

// The reader takes a moment to boot when it is powered up together with us
static const uint32_t READER_BOOT_MS = 500;
static const uint32_t STARTUP_STEP_MS = 200;

// Multiple polling runs a finite number of rounds (about 30 ms each). It is renewed long before they
// run out. The count is kept low because the reader carries on by itself if we reset.
static const uint16_t POLL_ROUNDS = 128;
static const uint32_t POLL_RENEW_MS = 500;

// Every round produces a frame, even an empty one, so silence means the reader is gone
static const uint32_t LINK_TIMEOUT_MS = 5000;

static const size_t MAX_BYTES_PER_LOOP = 512;

// Tag notification: RSSI (1), PC (2), EPC, CRC (2). Only 96 bit EPCs are reported.
static const size_t EPC_BYTES = 12;
static const size_t EPC_OFFSET = 3;
static const size_t TAG_PARAM_BYTES = EPC_BYTES + 5;

static const uint32_t CLEANUP_INTERVAL_MS = 1000;

void M5RFIDTextSensor::setup() {
  const uint32_t now = millis();
  this->last_frame_ms_ = now;
  this->last_command_ms_ = now;
  this->command_delay_ms_ = READER_BOOT_MS;
}

void M5RFIDTextSensor::loop() {
  this->read_frames_();

  const uint32_t now = millis();
  this->check_link_(now);
  if (now - this->last_command_ms_ >= this->command_delay_ms_)
    this->send_next_command_(now);
  if (now - this->last_cleanup_ms_ >= CLEANUP_INTERVAL_MS) {
    this->last_cleanup_ms_ = now;
    this->cleanup_old_tags_(now);
    const uint32_t discarded = this->parser_.take_discarded();
    if (discarded > 0)
      ESP_LOGD(TAG, "Skipped %" PRIu32 " invalid bytes from the reader", discarded);
  }
}

void M5RFIDTextSensor::read_frames_() {
  Frame frame;
  // Frames may be left over from the previous loop, see below
  while (this->parser_.next(frame)) {
    if (this->handle_frame_(frame))
      return;
  }
  for (size_t i = 0; i < MAX_BYTES_PER_LOOP && this->available() > 0; i++) {
    uint8_t byte;
    if (!this->read_byte(&byte))
      return;
    this->parser_.push(byte);
    while (this->parser_.next(frame)) {
      // Publishing runs the on_value automations, which can be slow. Do one per loop so that a group
      // of tags doesn't hold up everything else; the rest waits in the UART buffer.
      if (this->handle_frame_(frame))
        return;
    }
  }
}

bool M5RFIDTextSensor::handle_frame_(const Frame &frame) {
  this->last_frame_ms_ = millis();
  if (!this->link_up_) {
    this->link_up_ = true;
    this->status_clear_warning();
    ESP_LOGI(TAG, "Reader connected");
  }

  if (frame.type == TYPE_NOTIFICATION && (frame.command == CMD_SINGLE_POLL || frame.command == CMD_MULTI_POLL))
    return this->handle_tag_(frame);

  if (frame.type != TYPE_RESPONSE || frame.length == 0)
    return false;

  switch (frame.command) {
    case CMD_MODULE_INFO:
      ESP_LOGI(TAG, "Reader version: %.*s", (int) (frame.length - 1), (const char *) frame.param + 1);
      break;
    case CMD_GET_REGION:
      ESP_LOGI(TAG, "Region code: %02x", frame.param[0]);
      break;
    case CMD_ERROR:
      if (frame.param[0] != ERROR_NO_TAG)
        ESP_LOGD(TAG, "Reader error 0x%02X", frame.param[0]);
      break;
  }
  return false;
}

bool M5RFIDTextSensor::handle_tag_(const Frame &frame) {
  if (frame.length != TAG_PARAM_BYTES) {
    ESP_LOGV(TAG, "Ignoring tag without a 96 bit EPC");
    return false;
  }

  // Lowercase: runners.csv and the MQTT consumers match on the exact string
  static const char HEX_DIGITS[] = "0123456789abcdef";
  std::string epc;
  epc.reserve(EPC_BYTES * 2);
  for (size_t i = 0; i < EPC_BYTES; i++) {
    const uint8_t byte = frame.param[EPC_OFFSET + i];
    epc += HEX_DIGITS[byte >> 4];
    epc += HEX_DIGITS[byte & 0x0F];
  }
  if (!this->should_report_tag_(epc))
    return false;

  const int rssi = static_cast<int8_t>(frame.param[0]);
  ESP_LOGI(TAG, "Tag detected - RSSI: %d dBm, EPC: %s", rssi, epc.c_str());
  this->publish_state(epc + "," + std::to_string(rssi));
  return true;
}

void M5RFIDTextSensor::send_next_command_(uint32_t now) {
  this->last_command_ms_ = now;
  this->command_delay_ms_ = STARTUP_STEP_MS;
  switch (this->startup_step_) {
    case 0:
      // The reader may still be polling from before a reset and ignores queries while it does
      this->send_command_(CMD_STOP_POLL);
      this->startup_step_++;
      break;
    case 1:
      this->send_command_(CMD_MODULE_INFO, &INFO_SOFTWARE_VERSION, 1);
      this->startup_step_++;
      break;
    case 2:
      this->send_command_(CMD_GET_REGION);
      this->startup_step_++;
      break;
    default: {
      const uint8_t param[] = {0x22, POLL_ROUNDS >> 8, POLL_ROUNDS & 0xFF};
      this->send_command_(CMD_MULTI_POLL, param, sizeof(param));
      this->command_delay_ms_ = POLL_RENEW_MS;
      break;
    }
  }
}

void M5RFIDTextSensor::send_command_(uint8_t command, const uint8_t *param, size_t len) {
  uint8_t frame[FRAME_OVERHEAD + 3];
  if (len > sizeof(frame) - FRAME_OVERHEAD)
    return;
  this->write_array(frame, build_command(frame, command, param, len));
}

void M5RFIDTextSensor::check_link_(uint32_t now) {
  if (now - this->last_frame_ms_ < LINK_TIMEOUT_MS)
    return;
  ESP_LOGW(TAG, "No answer from the reader, check that it is connected");
  this->status_set_warning();
  this->link_up_ = false;
  this->last_frame_ms_ = now;
  this->startup_step_ = 0;
}

bool M5RFIDTextSensor::should_report_tag_(const std::string &epc) {
  const uint32_t now = millis();
  auto result = this->seen_tags_.emplace(epc, now);
  if (result.second)
    return true;
  uint32_t &last_seen = result.first->second;
  const bool report = now - last_seen >= this->dedup_timeout_ms_;
  last_seen = now;
  return report;
}

void M5RFIDTextSensor::cleanup_old_tags_(uint32_t now) {
  for (auto it = this->seen_tags_.begin(); it != this->seen_tags_.end();) {
    if (now - it->second > this->dedup_timeout_ms_ * 10) {
      it = this->seen_tags_.erase(it);
    } else {
      ++it;
    }
  }
}

void M5RFIDTextSensor::on_shutdown() {
  // Otherwise the reader keeps transmitting for a few seconds after we reset or go to sleep
  this->send_command_(CMD_STOP_POLL);
  this->flush();
}

void M5RFIDTextSensor::dump_config() {
  LOG_TEXT_SENSOR("", "M5RFID Text Sensor", this);
  ESP_LOGCONFIG(TAG, "  Dedup timeout: %" PRIu32 " ms", this->dedup_timeout_ms_);
  this->check_uart_settings(115200);
}

}  // namespace m5rfid
}  // namespace esphome
