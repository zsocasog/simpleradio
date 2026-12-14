#pragma once

#include <array>
#include <stdint.h>

// MSP4031 (ST7796S), 4" TN. The reference is the LCDWiki initialization
// https://www.lcdwiki.com/res/MSP4030_MSP4031/ST7796_Init.txt
// See ST7796S V1.0, sections 9.3.18-19 and 10.9 (gray voltage generator).
namespace Msp4031Gamma {
constexpr uint8_t Default = 3;
constexpr uint8_t Max = 6;
using Commands = std::array<uint8_t, 46>;

// V20 and V43 set the intermediate gray levels. Shift the same taps on
// both polarities, retaining the panel's original positive/negative offset.
// Keep the end points, interpolation fields, VCOM and supply settings.
// One step is a tap, not a measured gamma exponent or brightness percent.
constexpr Commands commands(uint8_t level) {
  const uint8_t shift = level > Max ? Max : level;
  const auto tap = [shift](uint8_t base) { return static_cast<uint8_t>(base - shift); };
  return {{
    0xF0, 1, 0xC3,
    0xF0, 1, 0x96,
    0xE0, 14, 0xF0, 0x09, 0x13, 0x12, 0x12, 0x2B, tap(0x3C),
              0x44, tap(0x4B), 0x1B, 0x18, 0x17, 0x1D, 0x21,
    0xE1, 14, 0xF0, 0x09, 0x13, 0x0C, 0x0D, 0x27, tap(0x3B),
              0x44, tap(0x4D), 0x0B, 0x17, 0x17, 0x1D, 0x21,
    0xF0, 1, 0x3C,
    0xF0, 1, 0x69,
    0xFF, 0xFF
  }};
}
}  // namespace Msp4031Gamma
