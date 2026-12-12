#pragma once

#include <stdint.h>

namespace VuDynamics {
constexpr uint32_t FrameMs = 18;

// Keep transients on the VU fast, independent of spectrum smoothing. The
// fourth power approximates exponential decay at irregular frame intervals.
constexpr float follow(float current, float target, uint32_t elapsedMs) {
  const float tau = target > current ? 9.0f : 42.0f;
  const float d = (4 * tau) / (4 * tau + elapsedMs);
  return target + (current - target) * d * d * d * d;
}

struct Channel {
  float envelope = 0;
  uint8_t current = 0, previous = 0;

  constexpr uint8_t update(uint8_t raw, uint16_t reference, uint32_t elapsedMs) {
    const float target = raw <= 2 ? 0.0f : raw * 127.0f / (reference < 50 ? 50 : reference);
    if (elapsedMs > 200) *this = {};
    envelope = follow(envelope, target > 127 ? 127 : target, elapsedMs);
    if (target == 0 && envelope < 2.5f) envelope = 0;
    previous = current;
    current = static_cast<uint8_t>(envelope + 0.5f);
    return current;
  }

  constexpr uint8_t level(int column, int halfCount) const {
    // At most one eighth of the previous frame at the outer edge.
    if (!current || halfCount < 2) return current;
    return static_cast<uint8_t>(current + (int(previous) - current) * column / (8 * (halfCount - 1)));
  }
};
}
