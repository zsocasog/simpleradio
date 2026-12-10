#pragma once
#include <stdint.h>

namespace FooterVolume {
constexpr uint32_t TransitionMs = 180, HoldMs = 1100;

struct Motion {
  bool active = false, presented = false;
  uint32_t openedAt = 0, touchedAt = 0;

  constexpr uint32_t progress(uint32_t now) const {
    const uint32_t age = now - touchedAt;
    if (age >= HoldMs + TransitionMs) return 0;
    const uint32_t entering = now - openedAt;
    const uint32_t limit = age > HoldMs ? HoldMs + TransitionMs - age : TransitionMs;
    return entering < limit ? entering : limit;
  }

  constexpr void touch(uint32_t now) {
    if (presented && now - touchedAt > HoldMs) openedAt = now - progress(now);
    active = true;
    touchedAt = now;
  }

  // Called only when the artwork has made room for the first visible frame.
  constexpr int frame(uint32_t now) {
    if (!active) return 0;
    if (!presented) {
      presented = true;
      touchedAt = openedAt = now;
    }
    if (now - touchedAt >= HoldMs + TransitionMs) {
      *this = {};
      return 0;
    }
    const uint32_t t = progress(now) * 255 / TransitionMs;
    return t * t * (765 - 2 * t) / (255 * 255);
  }
};

// Keep the physical left-to-right order when the two halves of a classic VU
// are indexed outwards from the centre.
constexpr int liveIndex(int column, int count, bool classic) {
  return classic && column < count / 2 ? count / 2 - 1 - column : column;
}

constexpr int interpolate(int from, int to, int mix) {
  return (from * (255 - mix) + to * mix + 127) / 255;
}
}
