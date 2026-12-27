#pragma once

#include <stdint.h>

namespace StationPickerPolicy {
constexpr uint32_t INPUT_SETTLE_MS = 120;
constexpr uint32_t IDLE_RETURN_MS = 20000;
constexpr uint32_t END_HOLD_MS = 1200;

// Position follows elapsed time, including a reading pause at both ends.
// A busy display may skip pixels without slowing the next row down.
constexpr int textOffset(uint32_t elapsed, int overflow, bool compact) {
  if (overflow <= 0) return 0;
  const uint32_t pixelMs = compact ? 48 : 36;
  const uint32_t travel = static_cast<uint32_t>(overflow) * pixelMs;
  const uint32_t half = END_HOLD_MS + travel;
  const uint32_t phase = elapsed % (2 * half);
  const uint32_t leg = phase % half;
  const int pixels = leg <= END_HOLD_MS ? 0 : (leg - END_HOLD_MS) / pixelMs;
  return phase < half ? pixels : overflow - pixels;
}
constexpr uint32_t READY_LOGO_RECHECK_MS = 5000;
constexpr uint32_t MISSING_LOGO_RECHECK_MS = 1000;

constexpr int ROWS = 3;
constexpr int FOCUS = 1;

// Match the encoder's circular order. A short list never shows an entry twice.
constexpr int rowIndex(int focus, int count, int row) {
  if (focus < 0 || focus >= count || row < 0 || row >= ROWS) return -1;
  const int index = focus + row - FOCUS;
  if (index >= 0 && index < count) return index;
  if (count < ROWS) return -1;
  return index < 0 ? count - 1 : 0;
}

// A single set of boundaries drives both drawing and touch hit testing.
struct Layout {
  int height;
  constexpr int y(int base) const { return (base * height + 160) / 320; }
  constexpr int top(int row) const { return y(row == 0 ? 54 : row == FOCUS ? 123 : row == 2 ? 245 : 320); }
  constexpr int bandHeight(int row) const { return top(row + 1) - top(row); }
  constexpr int center(int row) const { return y(row == 0 ? 87 : row == FOCUS ? 184 : 281); }
  constexpr int rowAt(int py) const {
    if (py < top(0) || py >= height) return -1;
    return py < top(1) ? 0 : py < top(2) ? FOCUS : 2;
  }
};

constexpr bool elapsedAtLeast(uint32_t now, uint32_t since, uint32_t delay) {
  return static_cast<uint32_t>(now - since) >= delay;
}

constexpr bool idle(uint32_t now, uint32_t presented, uint32_t lastInput) {
  return elapsedAtLeast(now, presented, IDLE_RETURN_MS) && elapsedAtLeast(now, lastInput, IDLE_RETURN_MS);
}

inline bool autoPlayReady(uint32_t now, uint32_t opened, uint32_t changed,
                          uint32_t presented, uint32_t openGuard, uint32_t delay) {
  return changed != 0 && elapsedAtLeast(now, opened, openGuard) &&
         elapsedAtLeast(now, changed, delay) && elapsedAtLeast(now, presented, delay);
}
}
