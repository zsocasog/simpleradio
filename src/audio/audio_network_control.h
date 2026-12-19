#pragma once
#include <Arduino.h>
#include <atomic>
#include "hls_flac.h"

// The pump owns the Audio instance. Decoder errors can signal it asynchronously.
namespace SimpleRadioAudio {
void setHlsOwner(bool enabled);
void selectFlacSocket(uint16_t local, uint16_t remote);
using ContinueNetwork = bool (*)(void*);
inline ContinueNetwork continueNetwork = nullptr;
inline void* networkOwner = nullptr;
inline uint32_t lastNetworkYieldMs = 0;
// Decoder errors must return to the pump instead of connecting from the
// decoder task while its audio lock is held.
inline std::atomic<bool> restartRequested{false};

inline bool serviceNetwork(bool forceCheck = false) {
  const uint32_t now = millis();
  if (!forceCheck && now - lastNetworkYieldMs < 10) return true;
  lastNetworkYieldMs = now;
  // Header polling in the pinned library otherwise spins at priority 2 and
  // starves the main loop which applies stop/station commands at priority 1.
  vTaskDelay(1);
  return !continueNetwork || continueNetwork(networkOwner);
}
} // namespace SimpleRadioAudio
