#pragma once

// Edit this file before the first firmware upload to match the board wiring.
// Use 1 for enabled / true and 0 for disabled / false.

// ---------------------------------------------------------------------------
// Language
// ---------------------------------------------------------------------------
// Default UI language until one is saved under System. Built-ins: hu, en (alias eng).
// To add a new language, translate a copy of data/i18n/template.js.
#ifndef UI_LANGUAGE
#define UI_LANGUAGE hu
#endif

// ---------------------------------------------------------------------------
// Display profile
// ---------------------------------------------------------------------------
// Select only the profile here. Driver, logical size and safe bus defaults are
// derived below so a normal hardware build cannot accidentally pick bad timing.
#define DISPLAY_PROFILE_ILI9488_480X320  1
#define DISPLAY_PROFILE_ST7796_480X320   2
#define DISPLAY_PROFILE_ILI9341_320X240  3

#ifndef DISPLAY_PROFILE
#define DISPLAY_PROFILE 2
#endif

// Both 1 and 3 are landscape. Switch between them for a 180-degree turn.
// The touch coordinates follow this setting automatically.
#define DISPLAY_ROTATION 3

// Display SPI pins
#define TFT_MOSI_PIN  11
#define TFT_SCLK_PIN  12
#define TFT_CS_PIN    10
#define TFT_DC_PIN     9
#define TFT_RST_PIN    8
#define TFT_BL_PIN    14

// Optional FT6236 / FT6336U capacitive touch, independent of IR and encoders.
// Set these to the two ESP32 GPIOs actually wired to the module's touch I2C bus.
#ifndef HAS_TOUCH
#define HAS_TOUCH 1
#endif
#ifndef TOUCH_SDA_PIN
#define TOUCH_SDA_PIN 13
#endif
#ifndef TOUCH_SCL_PIN
#define TOUCH_SCL_PIN 21
#endif
// Only set for a separately wired, active-low CTP_RST. If reset is shared
// with the TFT, the display driver already pulses it; keep this at -1.
#ifndef TOUCH_RST_PIN
#define TOUCH_RST_PIN 4
#endif
// Orientation of the touch glass relative to the native portrait LCD.
// 0..3 = quarter turns; add 4 for mirrored glass.
#ifndef TOUCH_OFFSET_ROTATION
#define TOUCH_OFFSET_ROTATION 0
#endif

// ---------------------------------------------------------------------------
// I2S audio output
// ---------------------------------------------------------------------------
#define I2S_BCLK_PIN  7
#define I2S_LRC_PIN   6
#define I2S_DOUT_PIN  5

// ---------------------------------------------------------------------------
// Optional IR receiver
// ---------------------------------------------------------------------------
#ifndef HAS_IR
#define HAS_IR  1
#endif
#define IR_PIN_HW 15

// ---------------------------------------------------------------------------
// Optional rotary encoders
// ---------------------------------------------------------------------------
// Number of physically installed encoders: 0, 1 or 2. The firmware and WebUI
// derive every encoder capability from this single value.
#ifndef ENCODER_COUNT
#define ENCODER_COUNT 1
#endif

#define HAS_ENCODER1  (ENCODER_COUNT >= 1)
#define ENC1_A_PIN   18
#define ENC1_B_PIN   17
#define ENC1_SW_PIN  16

#define HAS_ENCODER2  (ENCODER_COUNT >= 2)
#define ENC2_A_PIN   -1
#define ENC2_B_PIN   -1
#define ENC2_SW_PIN  -1

// ---------------------------------------------------------------------------
// Built-in board RGB LED
// ---------------------------------------------------------------------------
// ESP32-S3-DevKitC-1 uses 48 on the original board, 38 on v1.1.
// Reserve and clear both on this build. Set the unused pin to -1 on a known board.
#define DISABLE_BOARD_RGB_LED  true
#define BOARD_RGB_LED_PIN      48
#define BOARD_RGB_LED_ALT_PIN  38

// ---------------------------------------------------------------------------
// Optional front-panel RGB LED for encoder illumination
// ---------------------------------------------------------------------------
#define RGB_LED_NONE      0
#define RGB_LED_PWM       1
#define RGB_LED_NEOPIXEL  2

// Defaults for older config.json files. The WebUI can now choose the type,
// approved GPIO pins, pixel count and color order; hardware changes need reboot.
#define FRONT_RGB_LED_TYPE 0

// PWM RGB LED pins. Only used with RGB_LED_PWM.
#define FRONT_RGB_R_PIN 40
#define FRONT_RGB_G_PIN 39
#define FRONT_RGB_B_PIN 41
#define FRONT_RGB_INVERTED 0
// WS2812-style LED pin. Only used with RGB_LED_NEOPIXEL.
#define FRONT_RGB_DATA_PIN -1

// ---------------------------------------------------------------------------
// Derived display defaults. Usually do not edit below this line.
// ---------------------------------------------------------------------------
// Electrical inversion is panel-specific. It is independent of the light/dark
// UI palette and the RGB/BGR channel order. Override only for a different glass.
#ifndef DISPLAY_INVERT_PANEL
  #define DISPLAY_INVERT_PANEL (DISPLAY_PROFILE == DISPLAY_PROFILE_ILI9488_480X320)
#endif
#ifndef DISPLAY_RGB_ORDER
  #define DISPLAY_RGB_ORDER 0  // LovyanGFX MADCTL: 0 = BGR, 1 = RGB
#endif
#define DISPLAY_ILI9488  9488
#define DISPLAY_ST7796   7796
#define DISPLAY_ILI9341  9341

#if DISPLAY_PROFILE == DISPLAY_PROFILE_ST7796_480X320
  #define DISPLAY_DRIVER        DISPLAY_ST7796
  #define DISPLAY_PANEL_WIDTH   320
  #define DISPLAY_PANEL_HEIGHT  480
  #define DISPLAY_WIDTH         480
  #define DISPLAY_HEIGHT        320
  #define DISPLAY_OFFSET_X      0
  #define DISPLAY_OFFSET_Y      0
  #define DISPLAY_SPI_WRITE_HZ  40000000
#elif DISPLAY_PROFILE == DISPLAY_PROFILE_ILI9341_320X240
  #define DISPLAY_DRIVER        DISPLAY_ILI9341
  #define DISPLAY_PANEL_WIDTH   240
  #define DISPLAY_PANEL_HEIGHT  320
  #define DISPLAY_WIDTH         320
  #define DISPLAY_HEIGHT        240
  #define DISPLAY_OFFSET_X      0
  #define DISPLAY_OFFSET_Y      0
  #define DISPLAY_SPI_WRITE_HZ  40000000
#else
  #define DISPLAY_DRIVER        DISPLAY_ILI9488
  #define DISPLAY_PANEL_WIDTH   320
  #define DISPLAY_PANEL_HEIGHT  480
  #define DISPLAY_WIDTH         480
  #define DISPLAY_HEIGHT        320
  #define DISPLAY_OFFSET_X      0
  #define DISPLAY_OFFSET_Y      0
  #define DISPLAY_SPI_WRITE_HZ  40000000
#endif

#define DISPLAY_SPI_HOST  SPI2_HOST
#define DISPLAY_SPI_MODE  0
