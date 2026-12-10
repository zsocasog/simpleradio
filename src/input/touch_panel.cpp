#include "touch_panel.h"

#if HAS_TOUCH
#include <Arduino.h>
#include <Wire.h>
#include <driver/gpio.h>
#include "../config/pins.h"

namespace TouchPanel {
namespace {
constexpr uint8_t address = 0x38;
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
}

bool begin() {
  if (!Wire.begin(TOUCH_SDA_PIN, TOUCH_SCL_PIN, 400000)) return false;
  Wire.setTimeOut(8);
#if TOUCH_RST_PIN >= 0
  pinMode(TOUCH_RST_PIN, OUTPUT);
  digitalWrite(TOUCH_RST_PIN, LOW);
  delay(10);
  digitalWrite(TOUCH_RST_PIN, HIGH);
  delay(10);
#endif
  uint8_t chip = 0;
  bool found = false;
  for (int attempt = 0; attempt < 5 && !found; ++attempt) {
    if (attempt) delay(40);
    found = readRegisters(0xa3, &chip, 1) && (chip == 0x36 || chip == 0x64);
  }
  Serial.printf("[touch] FT6x36 %s (ID 0x%02x)\n", found ? "ready" : "not detected", chip);
  return found;
}

Sample read() {
  static bool retrying = false;
  static uint32_t failedAt = 0;
  if (retrying && millis() - failedAt < 250) return {Contact::Cancel};
  uint8_t frame[5];
  retrying = !readRegisters(0x02, frame, sizeof(frame));
  if (retrying) {
    failedAt = millis();
    return {Contact::Cancel};
  }
  constexpr int rotation = (DISPLAY_ROTATION + TOUCH_OFFSET_ROTATION) & 3;
  return decode(frame, rotation, TOUCH_OFFSET_ROTATION & 4, DISPLAY_WIDTH, DISPLAY_HEIGHT);
}
}
#endif
