#pragma once
#include <array>
#include <stdint.h>

namespace GraphicEq {
constexpr int BandCount = 10;
constexpr int LimitDb = 12;
using Bands = std::array<int8_t, BandCount>;

struct Settings {
  bool enabled = true;
  Bands gains{};

  bool operator==(const Settings& other) const {
    return enabled == other.enabled && gains == other.gains;
  }
};

void configure(const Settings& settings);
void streamStarted(uint32_t rate);
void process(int32_t* stereo, int frames);
struct Statistics {
  uint32_t sampleRate = 0;
  uint32_t filteredFrames = 0;
  uint8_t activeBands = 0;
};
Statistics statistics();
}
