#include "status_led.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include "../config/app_config.h"
#include "../config/hardware_config.h"
#include "../state/player_state.h"

struct LedRgb {
  uint8_t r;
  uint8_t g;
  uint8_t b;
};

static LedRgb themeRgb(const String& theme) {
  if (theme == "amber") return {220, 168, 79};
  if (theme == "blue") return {93, 141, 240};
  if (theme == "cyan") return {66, 200, 216};
  if (theme == "red" || theme == "ruby") return {242, 2, 2};
  return {105, 229, 141};
}

static uint8_t hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return 0;
}

static uint8_t hexByte(const String& text, uint8_t offset) {
  return (hexNibble(text[offset]) << 4) | hexNibble(text[offset + 1]);
}

static LedRgb parseHexColor(const String& value) {
  String color = value;
  color.trim();
  if (color.length() == 7 && color[0] == '#') {
    return {hexByte(color, 1), hexByte(color, 3), hexByte(color, 5)};
  }
  return themeRgb("green");
}

static LedRgb configThemeRgb(const AppConfig& config) {
  if (config.themeAccent == "custom") return parseHexColor(config.themeCustomColor);
  return themeRgb(config.themeAccent);
}

StatusLed& StatusLed::instance() {
  static StatusLed led;
  return led;
}

void StatusLed::begin() {
  activeHardware = AppConfig::instance().frontLedHardware();
  disableBoardLed();
  configureFrontLed();
  applyConfig();
}

void StatusLed::disableBoardLed() {
  for (int pin : {BOARD_RGB_LED_PIN, BOARD_RGB_LED_ALT_PIN}) {
    if (!FrontLedPolicy::boardLedPin(pin) || FrontLedPolicy::primaryPin(pin)) continue;
    rgbLedWrite(pin, 0, 0, 0);
    // Release the temporary RMT channel before setting up the external LEDs.
    rmtDeinit(pin);
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
  }
}

void StatusLed::fail(const char* reason) {
  configured = false; errorCode = reason;
  Serial.printf("[led] disabled: %s; radio continues without LED output\n", reason);
}

void StatusLed::parkPwmPins() {
  // Reset leaves some pins as inputs/JTAG. A connected RGB LED must not
  // depend on their floating level, including when its saved type is "none".
  for (int pin : {activeHardware.redPin, activeHardware.greenPin, activeHardware.bluePin}) {
    if (!FrontLedPolicy::allowedPin(pin)) continue;
    pinMode(pin, OUTPUT);
    digitalWrite(pin, activeHardware.inverted ? HIGH : LOW);
  }
}

void StatusLed::configureFrontLed() {
  using namespace FrontLedPolicy;
  if (!valid(activeHardware)) { fail("invalid-hardware"); return; }
  if (activeHardware.type == Type::None) { parkPwmPins(); return; }
  if (activeHardware.type == Type::Pwm) {
    const int pins[] = {activeHardware.redPin, activeHardware.greenPin, activeHardware.bluePin};
    int attached = 0;
    for (int pin : pins) {
      // Set the inactive level before attaching PWM, including common-anode LEDs.
      pinMode(pin, OUTPUT); digitalWrite(pin, activeHardware.inverted ? HIGH : LOW);
      if (!ledcAttach(pin, 5000, 8)) {
        for (int i = 0; i < attached; ++i) { ledcDetach(pins[i]); pinMode(pins[i], OUTPUT); digitalWrite(pins[i], activeHardware.inverted ? HIGH : LOW); }
        fail("pwm-unavailable"); return;
      }
      ledcWrite(pin, pwm(0, activeHardware.inverted)); ++attached;
    }
    configured = true; return;
  }
  const bool separate = activeHardware.separateLogo();
  const unsigned ringSymbols = symbols(separate ? activeHardware.ringCount() : activeHardware.count);
  const unsigned totalSymbols = ringSymbols + (separate ? symbols(activeHardware.logoCount) : 0);
  // RMT's interrupt encoder must never read PSRAM while the flash cache is off.
  // Allocate once at boot, before audio starts; no LED task or per-frame heap.
  ringOutput.buffer = static_cast<rmt_data_t*>(heap_caps_calloc(totalSymbols, sizeof(rmt_data_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  if (!ringOutput.buffer) { fail("memory"); return; }
  auto start = [](int pin) {
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
    if (!rmtInit(pin, RMT_TX_MODE, RMT_MEM_NUM_BLOCKS_1, 10000000)) return false;
    rmtSetEOT(pin, LOW);
    return true;
  };
  const bool ringReady = start(activeHardware.dataPin);
  if (!ringReady || (separate && !start(activeHardware.logoDataPin))) {
    if (ringReady) rmtDeinit(activeHardware.dataPin);
    free(ringOutput.buffer); ringOutput.buffer = nullptr;
    fail(ringReady ? "logo-rmt-unavailable" : "rmt-unavailable"); return;
  }
  if (separate) logoOutput.buffer = ringOutput.buffer + ringSymbols;
  configured = true;
}

void StatusLed::writePwmPin(int pin, uint8_t value) {
  ledcWrite(pin, FrontLedPolicy::pwm(value, activeHardware.inverted));
}

void StatusLed::writeFrontLed(uint8_t r, uint8_t g, uint8_t b) {
  if (!configured) return;
  requestedFrame.color = {r, g, b};
  prepareFrame();
}

void StatusLed::prepareFrame() {
  const auto& config = AppConfig::instance();
  const bool active = config.frontLedEnabled && config.frontLedVolumeEnabled && !displayStandby && !displayOff;
  const bool continuous = active && config.frontLedVolumeAlways;
  if (!active || continuous) volumeCue.cancel();
  // Until the first nonblocking volume read, keep a continuous ring dark.
  requestedFrame.volume = continuous && !volumeCue.known ? 0 : volumeCue.volume;
  const bool lit = requestedFrame.color[0] || requestedFrame.color[1] || requestedFrame.color[2];
  requestedFrame.weight = lit ? (continuous ? 255 : volumeCue.weight(millis())) : 0;
  requestedFrame.startPixel = config.frontLedStartPixel;
  requestedFrame.reverse = config.frontLedReverse;
}

void StatusLed::flush() {
  using namespace FrontLedPolicy;
  if (!configured) return;
  if (!activeHardware.separateLogo()) {
    flushOutput(ringOutput, activeHardware.dataPin, activeHardware.count, requestedFrame);
    return;
  }
  // Independent outputs keep separate transfer state. Changing the volume
  // doesn't even send a new frame to the logo.
  Frame ring = requestedFrame;
  ring.logoCount = 0;
  Frame logo;
  logo.color = requestedFrame.logoColor;
  flushOutput(ringOutput, activeHardware.dataPin, activeHardware.ringCount(), ring);
  if (configured) flushOutput(logoOutput, activeHardware.logoDataPin, activeHardware.logoCount, logo);
}

void StatusLed::flushOutput(Output& output, int pin, int count, const FrontLedPolicy::Frame& frame) {
  using namespace FrontLedPolicy;
  if (output.transfer.inFlight) {
    const bool completed = rmtTransmitCompleted(pin);
    if (output.transfer.stalled(completed, micros())) { fail("rmt-timeout"); return; }
    if (!output.transfer.ready(completed)) return; // The encoder still owns this output's buffer.
    output.transfer.inFlight = false;
  }
  if (output.sentOnce && sameFrame(frame, output.sentFrame)) return;
  if (activeHardware.type == Type::Pwm) {
    const auto color = pixel(frame, 0, 1);
    writePwmPin(activeHardware.redPin, color[0]); writePwmPin(activeHardware.greenPin, color[1]); writePwmPin(activeHardware.bluePin, color[2]);
  } else {
    unsigned index = 0;
    for (int position = 0; position < count; ++position) {
      const auto rgb = pixel(frame, position, count);
      const auto colors = ordered(activeHardware.order, rgb[0], rgb[1], rgb[2]);
      for (uint8_t color : colors) for (int bit = 7; bit >= 0; --bit) {
        const bool one = color & (1U << bit);
        auto& symbol = output.buffer[index++];
        symbol.level0 = 1; symbol.duration0 = highTicks(one);
        symbol.level1 = 0; symbol.duration1 = lowTicks(one);
      }
    }
    auto& latch = output.buffer[index++];
    latch.level0 = 0; latch.duration0 = 3000; latch.level1 = 0; latch.duration1 = 1;
    if (!rmtWriteAsync(pin, output.buffer, index)) {
      if (++output.failures >= 3) fail("rmt-write");
      return;
    }
    output.transfer.started(micros());
  }
  output.failures = 0; output.sentOnce = true;
  output.sentFrame = frame;
}

void StatusLed::applyConfig() {
  if (!configured) return;

  AppConfig& config = AppConfig::instance();
  const LedRgb theme = configThemeRgb(config);
  const LedRgb rgb = config.frontLedUseTheme ? theme : parseHexColor(config.frontLedColor);
  const bool idle = displayStandby || displayOff;
  const auto& standby = config.frontLedStandby;
  const bool followDisplay = standby.mode == FrontLedPolicy::LightMode::Display;
  uint8_t brightness = 0;
  if (config.frontLedEnabled && config.frontLedRingEnabled) {
    brightness = config.frontLedBrightness;
    if (idle && followDisplay) brightness = displayOff ? 0 : standby.brightness;
  }

  using FrontLedPolicy::scaled;
  FrontLedPolicy::Color base{scaled(rgb.r, brightness), scaled(rgb.g, brightness), scaled(rgb.b, brightness)};
  if (idle && !followDisplay) {
    // Sync copies the normal base. Independent standby also works with a
    // dark active ring. Neither zone ever samples the animated volume frame.
    const LedRgb custom = parseHexColor(standby.color);
    base = FrontLedPolicy::lightColor(config.frontLedEnabled, standby.mode, base,
      {theme.r, theme.g, theme.b}, {custom.r, custom.g, custom.b}, standby.brightness);
  }
  // Use only boot-time geometry until the new RMT buffer is allocated on restart.
  requestedFrame.logoCount = activeHardware.type == FrontLedPolicy::Type::NeoPixel ? activeHardware.logoCount : 0;
  if (requestedFrame.logoCount) {
    // Both the standby clock and a sleeping LCD use the standby light setting.
    const auto& light = idle ? config.frontLedLogoStandby : config.frontLedLogo;
    const LedRgb custom = parseHexColor(light.color);
    requestedFrame.logoColor = FrontLedPolicy::lightColor(config.frontLedEnabled, light.mode, base,
      {theme.r, theme.g, theme.b}, {custom.r, custom.g, custom.b}, light.brightness);
  }
  writeFrontLed(base[0], base[1], base[2]);

  lastConfigRevision = config.revision();
}

void StatusLed::setDisplayBacklight(uint8_t, bool standby, bool screenOff) {
  // The LCD task only publishes its mode. Keep both zones and the RMT frame
  // on the main loop, including when standby changes during a volume fade.
  requestedDisplay.store(screenOff ? DisplayMode::Off : standby ? DisplayMode::Standby : DisplayMode::Active,
                         std::memory_order_relaxed);
}

void StatusLed::loop() {
  if (!configured) return;
  const DisplayMode mode = requestedDisplay.load(std::memory_order_relaxed);
  if (displayStandby != (mode == DisplayMode::Standby) || displayOff != (mode == DisplayMode::Off)) {
    displayStandby = mode == DisplayMode::Standby;
    displayOff = mode == DisplayMode::Off;
    applyConfig();
  }
  const uint32_t now = millis();
  if (uint32_t(now - lastVolumeCheckMs) >= 20) {
    lastVolumeCheckMs = now;
    const auto& config = AppConfig::instance();
    if (config.revision() != lastConfigRevision) applyConfig();
    uint8_t volume = 0;
    if (config.frontLedVolumeEnabled && config.frontLedEnabled && !displayStandby && !displayOff) {
      if (PlayerState::instance().tryVolume(volume)) volumeCue.observe(volume, !config.frontLedVolumeAlways, now);
    } else {
      volumeCue.cancel();
      volumeCue.known = false;
    }
    prepareFrame();
  }
  flush();
}
