#include "graphic_eq.h"
#include <freertos/FreeRTOS.h>

namespace GraphicEq {
namespace {
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
Settings requested;
uint32_t revision = 0, sampleRate = 0, epoch = 0;
Processor processor;
Statistics counters;
}

void configure(const Settings& settings) {
  portENTER_CRITICAL(&mux);
  if (!(requested == settings)) {
    requested = settings;
    ++revision;
  }
  portEXIT_CRITICAL(&mux);
}

void streamStarted(uint32_t rate) {
  portENTER_CRITICAL(&mux);
  sampleRate = rate;
  ++epoch;
  portEXIT_CRITICAL(&mux);
}

void process(int32_t* stereo, int frames) {
  if (!stereo || frames <= 0) return;
  static uint32_t seenRevision = 0, seenEpoch = 0;
  // Only a fixed-size snapshot crosses cores. All DSP state is decoder-owned.
  portENTER_CRITICAL(&mux);
  const bool reset = seenEpoch != epoch;
  const bool changed = reset || seenRevision != revision;
  const uint32_t rate = sampleRate;
  const Settings settings = requested;
  seenEpoch = epoch;
  seenRevision = revision;
  portEXIT_CRITICAL(&mux);
  if (changed) processor.update(settings, rate, reset);
  processor.run(stereo, frames);
  const int active = processor.activeBands();
  if (changed || active) {
    portENTER_CRITICAL(&mux);
    counters.sampleRate = rate;
    counters.activeBands = active;
    if (active) counters.filteredFrames += frames;
    portEXIT_CRITICAL(&mux);
  }
}

Statistics statistics() {
  portENTER_CRITICAL(&mux);
  const auto copy = counters;
  portEXIT_CRITICAL(&mux);
  return copy;
}
}
