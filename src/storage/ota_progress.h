#pragma once

#include <atomic>
#include <stdint.h>

// One word shared by AsyncTCP, the audio pump and the LCD task. Values 0..99
// are accepted upload bytes in percent. Only successful finalization can
// publish 100, including a complete restore of user files for a WebUI update.
namespace OtaProgress {
constexpr int32_t Idle = -1;
constexpr int32_t Stopping = -2;
constexpr int32_t Failed = -3;
constexpr int32_t Recovery = -4;
constexpr int32_t Complete = 100;
inline std::atomic<int32_t> state{Idle};

// The LCD task is the sole writer. The HTTP completion response can sample
// these counters without blocking the display or doing flash I/O.
struct FrameTiming {
  std::atomic<uint32_t> frames{0}, spanMs{0}, maxGapMs{0}, gapsOver100Ms{0};
  void record(bool first, uint32_t gap) {
    if (first) {
      spanMs = 0;
      maxGapMs = 0;
      gapsOver100Ms = 0;
      frames = 1;
      return;
    }
    spanMs += gap;
    if (gap > maxGapMs.load()) maxGapMs = gap;
    if (gap > 100) ++gapsOver100Ms;
    ++frames;
  }
};
inline FrameTiming timing;

inline int32_t current() { return state.load(); }
inline bool holding() {
  const auto value = current();
  return value != Idle && value != Failed;
}
inline void requestStop() { state.store(Stopping); }
inline void audioStopped() {
  // A slow connection can return after the HTTP handler already timed out.
  int32_t expected = Stopping;
  state.compare_exchange_strong(expected, 0);
}
inline void accepted(uint32_t bytes, uint32_t total) {
  if (!total || bytes > total) return;
  const int32_t percent = bytes == total ? 99 : static_cast<int32_t>(uint64_t(bytes) * 100 / total);
  const int32_t previous = current();
  if (previous >= 0 && percent > previous) state.store(percent);
}
inline void complete() { state.store(Complete); }
inline void fail(bool needsRestore) { state.store(needsRestore ? Recovery : Failed); }
inline void dismissError() {
  int32_t expected = Failed;
  state.compare_exchange_strong(expected, Idle);
}
}  // namespace OtaProgress
