#pragma once

#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"
#include "frame_parser.h"
#include <map>
#include <string>

namespace esphome {
namespace m5rfid {

/// Keeps the reader in continuous polling and publishes "EPC,RSSI" for every tag that shows up.
/// Never waits for the reader: loop() only handles what the UART has already received.
class M5RFIDTextSensor : public Component, public text_sensor::TextSensor, public uart::UARTDevice {
 public:
  float get_setup_priority() const override { return esphome::setup_priority::LATE; }

  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;

  void set_dedup_timeout_ms(uint32_t timeout) { dedup_timeout_ms_ = timeout; }

 protected:
  void read_frames_();
  /// Returns true if a tag was published.
  bool handle_frame_(const Frame &frame);
  bool handle_tag_(const Frame &frame);
  void send_next_command_(uint32_t now);
  void send_command_(uint8_t command, const uint8_t *param = nullptr, size_t len = 0);
  void check_link_(uint32_t now);
  bool should_report_tag_(const std::string &epc);
  void cleanup_old_tags_(uint32_t now);

  FrameParser parser_;

  uint8_t startup_step_{0};
  uint32_t last_command_ms_{0};
  uint32_t command_delay_ms_{0};

  bool link_up_{false};
  uint32_t last_frame_ms_{0};

  // EPC -> last time it was seen
  std::map<std::string, uint32_t> seen_tags_;
  uint32_t last_cleanup_ms_{0};
  uint32_t dedup_timeout_ms_{1000};  // Don't report a tag again until it was away this long
};

}  // namespace m5rfid
}  // namespace esphome
