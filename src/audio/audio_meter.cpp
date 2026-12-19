#include "audio_meter.h"
#include "eq_settings.h"

#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>

static portMUX_TYPE meterMux = portMUX_INITIALIZER_UNLOCKED;

AudioMeter& AudioMeter::instance() {
  static AudioMeter meter;
  return meter;
}

void AudioMeter::setEnabled(bool value) {
  enabled = value;
  if (!value) {
    update(0, false);
  }
}

bool AudioMeter::isEnabled() const {
  return enabled;
}

void AudioMeter::update(uint16_t vuLevel, bool isActive) {
  unsigned long now = millis();

  portENTER_CRITICAL(&meterMux);
  active = isActive;
  left = isActive ? static_cast<uint8_t>(vuLevel & 0xFF) : 0;
  right = isActive ? static_cast<uint8_t>((vuLevel >> 8) & 0xFF) : 0;
  // Keep the strongest block from each channel until the LCD consumes it.
  // Discard the old window when a menu or an artwork redraw held up the LCD.
  if (!isActive || now - peakStartMs >= 45 || (!peakL && !peakR)) {
    peakStartMs = now;
    peakL = left;
    peakR = right;
  } else {
    if (left > peakL) peakL = left;
    if (right > peakR) peakR = right;
  }
  updatedMs = now;
  portEXIT_CRITICAL(&meterMux);
}

void AudioMeter::updateFromSamples(int32_t* samples, int16_t validSamples) {
  if (!enabled || !samples || validSamples <= 0) return;

  // Consider every decoded block. Bound work to 96 stereo frames per call.
  const int step = (int(validSamples) + 95) / 96;

  uint8_t peakLeft = 0;
  uint8_t peakRight = 0;
  uint32_t sumLeft = 0;
  uint32_t sumRight = 0;
  uint16_t count = 0;
  for (int i = 0; i < validSamples; i += step) {
    int32_t leftSample = samples[i * 2];
    int32_t rightSample = samples[i * 2 + 1];
    uint32_t absLeft = leftSample < 0 ? 0U - static_cast<uint32_t>(leftSample) : static_cast<uint32_t>(leftSample);
    uint32_t absRight = rightSample < 0 ? 0U - static_cast<uint32_t>(rightSample) : static_cast<uint32_t>(rightSample);
    sumLeft += absLeft >> 8;
    sumRight += absRight >> 8;
    ++count;
    uint8_t leftLevel = static_cast<uint8_t>(min<uint32_t>(127, absLeft >> 23));
    uint8_t rightLevel = static_cast<uint8_t>(min<uint32_t>(127, absRight >> 23));
    if (leftLevel > peakLeft) peakLeft = leftLevel;
    if (rightLevel > peakRight) peakRight = rightLevel;
  }

  if (count == 0) return;
  uint8_t avgLeft = static_cast<uint8_t>(min<uint32_t>(127, (sumLeft / count) >> 15));
  uint8_t avgRight = static_cast<uint8_t>(min<uint32_t>(127, (sumRight / count) >> 15));
  uint8_t leftLevel = static_cast<uint8_t>(min<uint16_t>(127, (static_cast<uint16_t>(avgLeft) * 3 + peakLeft) / 4));
  uint8_t rightLevel = static_cast<uint8_t>(min<uint16_t>(127, (static_cast<uint16_t>(avgRight) * 3 + peakRight) / 4));

  update(static_cast<uint16_t>(leftLevel) | (static_cast<uint16_t>(rightLevel) << 8), true);
}

AudioMeterSnapshot AudioMeter::takeFrame() {
  AudioMeterSnapshot out;

  portENTER_CRITICAL(&meterMux);
  const bool recent = millis() - peakStartMs < 45;
  out.left = recent && peakL > left ? peakL : left;
  out.right = recent && peakR > right ? peakR : right;
  peakL = peakR = 0;
  out.active = active;
  out.updatedMs = updatedMs;
  portEXIT_CRITICAL(&meterMux);
  return out;
}

void audio_process_raw_samples(int32_t* outBuff, int16_t validSamples) {
  if (outBuff && validSamples > 0) AudioMeter::instance().decodedBlocks.fetch_add(1, std::memory_order_relaxed);
  AudioMeter::instance().updateFromSamples(outBuff, validSamples);
  GraphicEq::process(outBuff, validSamples);
}

// Spectrum observes the actual I2S DMA output in audio_output.cpp. The decoder's
// pre-write callback is deliberately left to the library's no-op default.
