#pragma once
#include <stdint.h>

namespace OtaMotion {
constexpr uint32_t FrameMs = 33;

struct Sweep {
  uint32_t phase = 0;

  // 256 units per bar. Accumulate elapsed time, not uptime modulo a
  // changing length. A long erase should not skip a whole bar on resume.
  int32_t advance(uint32_t filled, uint32_t elapsedMs) {
    if (!filled) {
      phase = 0;
      return -1024;
    }
    phase += (elapsedMs > 48 ? 48 : elapsedMs) * 4U;
    const uint32_t span = filled + 768;
    if (phase >= span) phase %= span;
    return static_cast<int32_t>(phase) - 384;
  }
};
}  // namespace OtaMotion
