#pragma once

// Internal driver settings. Change wiring and options in hardware.ini only.
#include <radio_wiring.h>

#define DISPLAY_PROFILE_ILI9488_480X320  1
#define DISPLAY_PROFILE_ST7796_480X320   2
#define DISPLAY_PROFILE_ILI9341_320X240  3
#define HAS_ENCODER1 (ENCODER_COUNT >= 1)
#define HAS_ENCODER2 (ENCODER_COUNT >= 2)
#define DISABLE_BOARD_RGB_LED true
#define RGB_LED_NONE      0
#define RGB_LED_PWM       1
#define RGB_LED_NEOPIXEL  2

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

// I2S audio
#define I2S_BCLK   I2S_BCLK_PIN
#define I2S_LRC    I2S_LRC_PIN
#define I2S_DOUT   I2S_DOUT_PIN

// TFT SPI
#define TFT_MOSI  TFT_MOSI_PIN
#define TFT_SCLK  TFT_SCLK_PIN
#define TFT_CS    TFT_CS_PIN
#define TFT_DC    TFT_DC_PIN
#define TFT_RST   TFT_RST_PIN
#define TFT_BL    TFT_BL_PIN

// Optional IR receiver
#if HAS_IR
#define IR_PIN IR_PIN_HW
#else
#define IR_PIN -1
#endif

// Optional rotary encoders
#if HAS_ENCODER1
#define ENC1_A  ENC1_A_PIN
#define ENC1_B  ENC1_B_PIN
#define ENC1_SW ENC1_SW_PIN
#else
#define ENC1_A  -1
#define ENC1_B  -1
#define ENC1_SW -1
#endif

#if HAS_ENCODER2
#define ENC2_A  ENC2_A_PIN
#define ENC2_B  ENC2_B_PIN
#define ENC2_SW ENC2_SW_PIN
#else
#define ENC2_A  -1
#define ENC2_B  -1
#define ENC2_SW -1
#endif
