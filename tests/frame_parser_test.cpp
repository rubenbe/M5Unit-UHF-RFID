// Host test: just test
#include "../esphome/components/m5rfid/text_sensor/frame_parser.h"
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace esphome::m5rfid;
using Bytes = std::vector<uint8_t>;

#define CHECK(cond) \
  do { \
    if (!(cond)) { \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      exit(1); \
    } \
  } while (0)

// The tag notification example from the protocol PDF
static const Bytes TAG = {0xBB, 0x02, 0x22, 0x00, 0x11, 0xC9, 0x34, 0x00, 0x30, 0x75, 0x1F, 0xEB,
                          0x70, 0x5C, 0x59, 0x04, 0xE3, 0xD5, 0x0D, 0x70, 0x3A, 0x76, 0xEF, 0x7E};
static const Bytes NO_TAG = {0xBB, 0x01, 0xFF, 0x00, 0x01, 0x15, 0x16, 0x7E};

static std::vector<Frame> feed(FrameParser &parser, const Bytes &bytes) {
  std::vector<Frame> frames;
  Frame frame;
  for (uint8_t byte : bytes) {
    parser.push(byte);
    while (parser.next(frame))
      frames.push_back(frame);
  }
  return frames;
}

static Bytes operator+(Bytes a, const Bytes &b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

static Bytes notification(Bytes param) {
  Bytes out = {0xBB, 0x02, 0x22, 0x00, (uint8_t) param.size()};
  out = out + param;
  out.push_back(frame_checksum(out.data() + 1, out.size() - 1));
  out.push_back(0x7E);
  return out;
}

int main() {
  {  // A single tag
    FrameParser p;
    auto f = feed(p, TAG);
    CHECK(f.size() == 1 && f[0].type == 0x02 && f[0].command == 0x22 && f[0].length == 17);
    CHECK((int8_t) f[0].param[0] == -55 && f[0].param[3] == 0x30 && f[0].param[14] == 0x70);
    CHECK(p.take_discarded() == 0);
  }
  {  // Several tags and an empty round back to back
    FrameParser p;
    CHECK(feed(p, TAG + NO_TAG + TAG + TAG).size() == 4);
  }
  {  // A frame that arrives in two pieces
    FrameParser p;
    CHECK(feed(p, Bytes(TAG.begin(), TAG.begin() + 9)).empty());
    CHECK(feed(p, Bytes(TAG.begin() + 9, TAG.end())).size() == 1);
  }
  {  // Corrupt checksum: dropped, the next frame survives
    FrameParser p;
    Bytes bad = TAG;
    bad[10] ^= 0x01;
    CHECK(feed(p, bad + TAG).size() == 1);
    CHECK(p.take_discarded() == TAG.size());
  }
  {  // Every possible amount of lost bytes: following frames get through
    for (size_t cut = 0; cut < TAG.size(); cut++) {
      FrameParser p;
      auto f = feed(p, Bytes(TAG.begin(), TAG.begin() + cut) + TAG + NO_TAG + TAG);
      CHECK(f.size() == 3);
    }
  }
  {  // Header and end bytes inside an EPC
    FrameParser p;
    Bytes tag = notification({0xC9, 0x34, 0x00, 0xBB, 0x01, 0x22, 0x00, 0x08, 0x7E, 0xBB, 0x02, 0x27, 0x00, 0x7E,
                              0xBB, 0x3A, 0x76});
    CHECK(feed(p, tag + TAG).size() == 2);
    // ...also when its own header got lost: the fake header must not swallow real tags for good
    FrameParser q;
    CHECK(!feed(q, Bytes(tag.begin() + 1, tag.end()) + TAG + TAG + TAG + TAG).empty());
  }
  {  // Noise never overruns the buffer or blocks real frames for good
    srand(1);
    for (int run = 0; run < 2000; run++) {
      FrameParser p;
      Bytes noise;
      for (int i = rand() % 400; i > 0; i--)
        noise.push_back(rand() % 4 == 0 ? 0xBB : rand());
      feed(p, noise);
      CHECK(!feed(p, TAG + TAG + TAG + TAG + TAG).empty());
    }
  }
  {  // Commands, against the examples in the protocol PDF
    uint8_t out[16];
    const uint8_t poll[] = {0x22, 0x27, 0x10};
    const Bytes expect = {0xBB, 0x00, 0x27, 0x00, 0x03, 0x22, 0x27, 0x10, 0x83, 0x7E};
    CHECK(Bytes(out, out + build_command(out, 0x27, poll, 3)) == expect);
    const Bytes stop = {0xBB, 0x00, 0x28, 0x00, 0x00, 0x28, 0x7E};
    CHECK(Bytes(out, out + build_command(out, 0x28, nullptr, 0)) == stop);
  }
  printf("frame_parser: all tests passed\n");
}
