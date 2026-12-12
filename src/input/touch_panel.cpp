#include "touch_panel.h"

#if HAS_TOUCH
#include <Arduino.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <atomic>
#include "../config/pins.h"
#include "../config/logging.h"

namespace TouchPanel {
namespace {
constexpr uint8_t address = 0x38;
constexpr uint32_t busHz = 100000;
// Only the LCD task owns Wire. The web server reads the last observations.
std::atomic<const char*> status{"starting"};
std::atomic<int> chipId{-1}, vendorId{-1}, otherAddress{-1};
std::atomic<uint32_t> frames{0}, errors{0}, contacts{0}, invalidPoints{0}, pairedFrames{0};
std::atomic<uint32_t> invalidPairs{0}, pairMutes{0}, pairBrightness{0}, pairViews{0}, pairRejected{0};
std::atomic<const char*> lastPair{"idle"};
std::atomic<uint32_t> stationSwipes{0}, footerSwipes{0};
std::atomic<int> lastX{-1}, lastY{-1};
bool busStarted = false, inContact = false;
uint32_t lastProbe = 0;
constexpr bool availablePin(int pin) {
  return GPIO_IS_VALID_OUTPUT_GPIO(pin) &&
         pin != TFT_MOSI && pin != TFT_SCLK && pin != TFT_CS && pin != TFT_DC &&
         pin != TFT_RST && pin != TFT_BL && pin != I2S_BCLK && pin != I2S_LRC &&
         pin != I2S_DOUT && pin != IR_PIN && pin != ENC1_A && pin != ENC1_B &&
         pin != ENC1_SW && pin != ENC2_A && pin != ENC2_B && pin != ENC2_SW &&
         (!DISABLE_BOARD_RGB_LED || pin != BOARD_RGB_LED_PIN);
}
static_assert(availablePin(TOUCH_SDA_PIN) && availablePin(TOUCH_SCL_PIN) && TOUCH_SDA_PIN != TOUCH_SCL_PIN,
              "Configure two distinct, free touch I2C GPIOs in hardware_config.h");
static_assert(TOUCH_OFFSET_ROTATION >= 0 && TOUCH_OFFSET_ROTATION <= 7, "Invalid touch orientation");
static_assert(TOUCH_RST_PIN == -1 || (availablePin(TOUCH_RST_PIN) && TOUCH_RST_PIN != TOUCH_SDA_PIN &&
              TOUCH_RST_PIN != TOUCH_SCL_PIN), "Configure a free GPIO for the optional touch reset");

bool readRegisters(uint8_t reg, uint8_t* data, size_t count) {
  Wire.beginTransmission(address);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0 || Wire.requestFrom(address, count) != count) return false;
  return Wire.readBytes(data, count) == count;
}

uint8_t probeAddress(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission();
}

bool detect() {
  lastProbe = millis();
  if (!busStarted) {
    busStarted = Wire.begin(TOUCH_SDA_PIN, TOUCH_SCL_PIN, busHz);
    if (!busStarted) {
      status = "bus_init_failed";
      return false;
    }
    Wire.setTimeOut(10);
  }
  const uint8_t ack = probeAddress(address);
  if (ack != 0) {
    status = ack == 5 ? "bus_timeout" : "no_ack";
    return false;
  }
  uint8_t chip = 0, vendor = 0;
  if (!readRegisters(0xa3, &chip, 1)) {
    status = "id_read_failed";
    return false;
  }
  chipId = chip;
  vendorId = readRegisters(0xa8, &vendor, 1) ? vendor : -1;
  if (chip != 0x36 && chip != 0x64 && chip != 0x06) {
    status = "unsupported_id";
    return false;
  }
  // The interrupt pin is optional. Select polling on identified FT6x36 devices.
  Wire.beginTransmission(address);
  Wire.write(0xa4);
  Wire.write(0x00);
  Wire.endTransmission();
  Frame frame;
  if (!readRegisters(0x02, frame, sizeof(frame)) || (frame[0] & 15) > 2) {
    status = "frame_read_failed";
    return false;
  }
  otherAddress = -1;
  status = "ready";
  return true;
}
}

bool begin() {
#if TOUCH_RST_PIN >= 0
  pinMode(TOUCH_RST_PIN, OUTPUT);
  digitalWrite(TOUCH_RST_PIN, LOW);
  delay(10);
  digitalWrite(TOUCH_RST_PIN, HIGH);
#endif
  // FT6336U datasheet, table 3-5: allow 300 ms after reset before point data.
  delay(320);
  bool found = detect();
  if (!found) {
    delay(80);
    found = detect();
  }
  if (!found && busStarted && chipId.load() < 0) {
    // Address-only probes for common alternate touch modules. Never write
    // FT registers to another controller or scan the bus during playback.
    for (uint8_t candidate : {0x5d, 0x14, 0x15}) {
      if (probeAddress(candidate) == 0) {
        otherAddress = candidate;
        break;
      }
    }
  }
  Serial.printf("[touch] SDA=%d SCL=%d RST=%d %s chip=%d vendor=%d\n",
                TOUCH_SDA_PIN, TOUCH_SCL_PIN, TOUCH_RST_PIN, status.load(), chipId.load(), vendorId.load());
  return found;
}

bool retry() {
  return millis() - lastProbe >= 3000 && detect();
}

Diagnostics diagnostics() {
  return {status.load(), chipId.load(), vendorId.load(), otherAddress.load(),
          frames.load(), errors.load(), contacts.load(), invalidPoints.load(), pairedFrames.load(),
          invalidPairs.load(), pairMutes.load(), pairBrightness.load(), pairViews.load(), pairRejected.load(),
          stationSwipes.load(), footerSwipes.load(), lastPair.load(), lastX.load(), lastY.load()};
}

void recordSwipe(TouchControls::Action action) {
  using TouchControls::Action;
  if (action == Action::CycleFooter) ++footerSwipes;
  if (action == Action::Next || action == Action::Previous) ++stationSwipes;
}

void recordPair(const char* result, TouchControls::Action action) {
  using TouchControls::Action;
  switch (action) {
    case Action::PlayerMute: ++pairMutes; break;
    case Action::CommitBrightness: ++pairBrightness; break;
    case Action::CycleFooter: ++pairViews; break;
    default: ++pairRejected; break;
  }
  lastPair = result;
}

Sample read() {
  static bool retrying = false;
  static uint32_t failedAt = 0;
  if (retrying && millis() - failedAt < 250) return {Contact::Cancel};
  Frame frame;
  retrying = !readRegisters(0x02, frame, sizeof(frame));
  if (retrying) {
    failedAt = millis();
    ++errors;
    status = "frame_read_failed";
    return {Contact::Cancel};
  }
  ++frames;
  status = "ready";
  constexpr int rotation = (DISPLAY_ROTATION + TOUCH_OFFSET_ROTATION) & 3;
  const Sample sample = decode(frame, rotation, TOUCH_OFFSET_ROTATION & 4, DISPLAY_WIDTH, DISPLAY_HEIGHT);
  if (sample.contact == Contact::Single || sample.contact == Contact::Pair) {
    if (sample.contact == Contact::Pair) ++pairedFrames;
    if (!inContact) ++contacts;
    lastX = sample.x;
    lastY = sample.y;
    inContact = true;
  } else if (sample.contact == Contact::Unstable || sample.contact == Contact::Cancel) {
    ++invalidPoints;
    if ((frame[0] & 15) == 2) ++invalidPairs;
  } else inContact = false;
  return sample;
}
}
#endif
