#pragma once
#include <stdint.h>

// One initial connection, then a fixed number of retries for the same
// interruption. Opening TCP (or reading a playlist) is not playback.
struct StreamRetry {
  static constexpr uint8_t LIMIT = 5;
  static constexpr uint32_t START_TIMEOUT_MS = 25000;
  static constexpr uint32_t SILENCE_TIMEOUT_MS = 15000;
  static constexpr uint32_t STABLE_MS = 5000;
  uint8_t attempts = 0;
  bool pending = false;
  bool started = false;
  bool decoded = false;
  uint32_t lastProgress = 0;
  uint32_t firstAudio = 0;
  uint32_t sequence = 0;

  constexpr void begin(uint32_t now, uint32_t frames) {
    if (pending && attempts < LIMIT) ++attempts;
    pending = false;
    started = true;
    decoded = false;
    sequence = frames;
    lastProgress = now;
  }
  constexpr bool observe(uint32_t now, uint32_t frames) {
    if (!started || frames == sequence) return false;
    const bool first = !decoded;
    if (first || now - lastProgress > 1500) firstAudio = now;
    decoded = true;
    sequence = frames;
    lastProgress = now;
    if (now - firstAudio >= STABLE_MS) attempts = 0;
    return first;
  }
  constexpr bool stalled(uint32_t now) const {
    return started && now - lastProgress >= (decoded ? SILENCE_TIMEOUT_MS : START_TIMEOUT_MS);
  }
  constexpr void failed() {
    pending = true;
    started = false;
    decoded = false;
  }
  constexpr bool exhausted(bool enabled) const { return pending && (!enabled || attempts >= LIMIT); }
  constexpr bool due(uint32_t now, uint32_t failedAt, uint32_t delayMs) const {
    return pending && attempts < LIMIT && now - failedAt >= delayMs;
  }
};
