#include "../../src/display/msp4031_gamma.h"
#include "../../src/display/msp4031_color.h"
using namespace Msp4031Gamma;

constexpr Commands original = {{
  0xF0, 1, 0xC3, 0xF0, 1, 0x96,
  0xE0, 14, 0xF0, 9, 0x13, 0x12, 0x12, 0x2B, 0x3C, 0x44, 0x4B, 0x1B, 0x18, 0x17, 0x1D, 0x21,
  0xE1, 14, 0xF0, 9, 0x13, 0x0C, 0x0D, 0x27, 0x3B, 0x44, 0x4D, 0x0B, 0x17, 0x17, 0x1D, 0x21,
  0xF0, 1, 0x3C, 0xF0, 1, 0x69, 0xFF, 0xFF
}};

constexpr bool checkCommands() {
  for (int level = 0; level <= 255; ++level) {
    auto cmd = commands(level);
    // Two 14-byte payloads start at 8 and 24. All other fields, including
    // both endpoints, polarity offsets and command locks, must stay intact.
    for (unsigned i = 0; i < cmd.size(); ++i) {
      const bool tap = i == 14 || i == 16 || i == 30 || i == 32;
      const int shift = tap ? (level > Max ? Max : level) : 0;
      if (cmd[i] + shift != original[i]) return false;
    }
  }
  return true;
}
static_assert(Default == 3 && Max == 6);
static_assert(checkCommands());

// ST7796S section 10.9. Compare the ordered resistor ladder positions,
// not physical luminance. Every other level interpolates between anchors.
constexpr bool ordered(const uint8_t* v) {
  const double v2 = 1 + v[2], v20 = 1 + v[6], v43 = 1 + v[8], v61 = 65 + v[12];
  const auto mix = [](double a, double b, double weight, double total) {
    return b + (a - b) * weight / total;
  };
  const double positions[] = {
    static_cast<double>(v[0] & 15), 1.0 + v[1], v2,
    mix(v2, v20, 57 - v[3], 60), mix(v2, v20, 47 - v[4], 60),
    mix(v2, v20, 21 - (v[5] & 15), 60), v20,
    mix(v20, v43, 20 - (v[7] & 7), 25), mix(v20, v43, 11 - (v[7] >> 4), 25), v43,
    mix(v43, v61, 54 - (v[9] & 15), 60), mix(v43, v61, 44 - v[10], 60),
    mix(v43, v61, 34 - v[11], 60), v61, 65.0 + v[13], 106.0 + (v[0] >> 4)
  };
  for (unsigned i = 1; i < sizeof(positions) / sizeof(*positions); ++i)
    if (positions[i] <= positions[i-1]) return false;
  return true;
}

constexpr bool checkPolarity() {
  for (int level = 0; level <= Max; ++level) {
    auto cmd = commands(level);
    if (!ordered(cmd.data() + 8) || !ordered(cmd.data() + 24)) return false;
  }
  return true;
}
static_assert(checkPolarity());

// Captured from the MSP4031 preview at gamma 3, contrast 115%,
// saturation 135%, color light 105%, black 0 and neutral RGB gains.
static_assert(Msp4031Color::Contrast == 115 && Msp4031Color::Saturation == 135 &&
              Msp4031Color::ColorLight == 105);

constexpr bool checkPanelColors() {
  using Msp4031Color::correct;
  // Calibrate the swapped pixels in the slide cache exactly as on direct SPI.
  for (auto color : {0x0000, 0xffff, 0x4208, 0x5c7e, 0x465b, 0xdd49, 0xba49}) {
    const uint16_t packet = Msp4031Color::correctWire(__builtin_bswap16(color));
    if (__builtin_bswap16(packet) != correct(color)) return false;
  }
  for (auto color : {0x0000, 0xffff, 0xf800, 0x07e0, 0x001f}) {
    if (correct(color) != color) return false;
  }
  uint16_t last = 0;
  for (int i = 0; i < 256; ++i) {
    const uint16_t gray = ((i >> 3) << 11) | ((i >> 2) << 5) | (i >> 3);
    const uint16_t mapped = correct(gray);
    if (mapped < last || (mapped >> 11) != (mapped & 31)) return false;
    last = mapped;
  }
  return correct(0x4208) == 0x39c7 && correct(0xc618) == 0xce59 &&
         correct(0xdd49) == 0xfda4 && correct(0x5c7e) == 0x44bf &&
         correct(0x465b) == 0x171f && correct(0xba49) == 0xe1c7;
}
static_assert(checkPanelColors());
