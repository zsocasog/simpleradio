#pragma once

#include <Arduino.h>
#include <atomic>
#include <esp32-hal-rmt.h>
#include "front_led_policy.h"

class StatusLed {
public:
  static StatusLed& instance();

  void begin();
  void loop();
  void applyConfig();
  void setDisplayBacklight(uint8_t brightness, bool standby, bool screenOff);
  const FrontLedPolicy::Hardware& hardware() const { return activeHardware; }
  bool ready() const { return errorCode == nullptr; }
  const char* error() const { return errorCode ? errorCode : ""; }

private:
  StatusLed() = default;

  void disableBoardLed();
  void configureFrontLed();
  void parkPwmPins();
  void writeFrontLed(uint8_t r, uint8_t g, uint8_t b);
  void writePwmPin(int pin, uint8_t value);
  void prepareFrame();
  struct Output {
    FrontLedPolicy::Transfer transfer;
    FrontLedPolicy::Frame sentFrame;
    rmt_data_t* buffer = nullptr;
    uint8_t failures = 0;
    bool sentOnce = false;
  };
  void flushOutput(Output& output, int pin, int count, const FrontLedPolicy::Frame& frame);
  void flush();
  void fail(const char* reason);
  FrontLedPolicy::Hardware activeHardware;
  Output ringOutput, logoOutput;
  FrontLedPolicy::VolumeCue volumeCue;
  FrontLedPolicy::Frame requestedFrame;
  const char* errorCode = nullptr;
  bool configured = false;
  enum class DisplayMode : uint8_t { Active, Standby, Off };
  std::atomic<DisplayMode> requestedDisplay{DisplayMode::Active};
  uint32_t lastConfigRevision = 0;
  bool displayStandby = false;
  bool displayOff = false;
  unsigned long lastVolumeCheckMs = 0;
};
