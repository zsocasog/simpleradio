#pragma once

#include <atomic>
#include <stdint.h>

// Only the AsyncTCP OTA handler mounts/unmounts LittleFS. Close admission
// before waiting for in-flight work, so even a task preempted immediately
// before open() cannot race the snapshot, LittleFS.end() or restore.
namespace OtaAccess {
constexpr uint32_t CLOSED = 1u << 31;
inline std::atomic<uint32_t> state{0};

inline void pause() { state.fetch_or(CLOSED); }
inline bool paused() { return (state.load() & CLOSED) != 0; }
inline bool drained() { return state.load() == CLOSED; }
// A timeout may leave existing users. Never reset their count.
inline void resume() { state.fetch_and(~CLOSED); }

class Session {
  bool admitted_ = false;
public:
  Session() {
    uint32_t current = state.load();
    while (!(current & CLOSED)) {
      if (state.compare_exchange_weak(current, current + 1)) {
        admitted_ = true;
        break;
      }
    }
  }
  ~Session() { if (admitted_) state.fetch_sub(1); }
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;
  explicit operator bool() const { return admitted_; }
};
} // namespace OtaAccess
