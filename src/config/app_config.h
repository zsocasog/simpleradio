#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>
#include "hardware_config.h"
#include "ir_remote_policy.h"
#include "../led/front_led_policy.h"

namespace I18n { struct Pack; }

enum class DisplayClockStyle : uint8_t {
  Digital = 0,
  Analog = 1
};

enum class DisplayFooterMode : uint8_t {
  Vu = 0,
  Volume = 1,
  Off = 2,
  Station = 3,
  DateTime = 4,
  Spectrum = 5,
  Controls = 6
};

enum class DisplayVuStyle : uint8_t {
  Bars = 0,
  Symmetric = 1,
  Classic = 2
};

class AppConfig {
public:
  static AppConfig& instance();

  void load();
  bool save();
  bool saveLanguage(const I18n::Pack& language);
  static void writeLanguageOptions(JsonDocument& doc);
  uint32_t revision() const;
  DisplayFooterMode lcdFooterMode() const;
#if HAS_TOUCH
  void readEqPresets(JsonDocument& result) const;
#endif
  void applyTimeZone() const;

  String toJson() const;
  bool applyJson(const JsonDocument& doc);
  static bool normalizeIrRemoteLayout(const String& source, String& normalized);
  static bool validateIrRemoteCodeMap(const String& source);

  bool displayInvert = false;
  uint8_t brightness = 230;
  bool displayIdleEnabled = true;
  bool displayIdleBlank = false;
  uint16_t displayIdleSeconds = 30;
  uint8_t displayIdleBrightness = 38;
  bool displayClockEnabled = true;
  String displayClockStyle = "digital";
  String displayFooterMode = "spectrum";
  bool touchGuideSeen = false;
  uint16_t touchDoubleTapMs = 240;
  String displayArtworkMode = "album";
  String displayVuStyle = "bars";
  String themeAccent = "amber";
  String themeCustomColor = "#a9f7bf";
  DisplayClockStyle displayClockStyleId = DisplayClockStyle::Digital;
  DisplayFooterMode displayFooterModeId = DisplayFooterMode::Spectrum;
  DisplayVuStyle displayVuStyleId = DisplayVuStyle::Bars;
  String timeZone = "CET-1CEST,M3.5.0/2,M10.5.0/3";
  bool autoBrightness = true;
  bool solarBrightness = false;
  int16_t solarLatitudeE2 = 4750;    // Budapest, in hundredths of a degree.
  int16_t solarLongitudeE2 = 1904;
  uint8_t dayBrightness = 204;
  uint8_t nightBrightness = 38;
  uint16_t dayStartMinute = 7 * 60;
  uint16_t nightStartMinute = 20 * 60;

  bool irEnabled = false;
  uint8_t irSensitivity = 40;
  String irActionLearning;
  String irRemoteProfile = "rcnec21";
  String irRemoteCustom;
  uint64_t irPrev = 0;
  uint64_t irNext = 0;
  uint64_t irToggle = 0;
  uint64_t irVolUp = 0;
  uint64_t irVolDown = 0;
  uint64_t irMute = 0;
  uint64_t irPower = 0;
  uint64_t irUp = 0;
  uint64_t irDown = 0;
  uint64_t irLeft = 0;
  uint64_t irRight = 0;
  uint64_t irOk = 0;
  uint64_t irList = 0;
  uint64_t irBack = 0;
  uint64_t irDigit0 = 0;
  uint64_t irDigit1 = 0;
  uint64_t irDigit2 = 0;
  uint64_t irDigit3 = 0;
  uint64_t irDigit4 = 0;
  uint64_t irDigit5 = 0;
  uint64_t irDigit6 = 0;
  uint64_t irDigit7 = 0;
  uint64_t irDigit8 = 0;
  uint64_t irDigit9 = 0;
  uint64_t irStar = 0;
  uint64_t irHash = 0;
  uint64_t irStation1 = 0;
  uint64_t irStation2 = 0;
  uint64_t irStation3 = 0;
  uint64_t irStation4 = 0;
  uint64_t irStation5 = 0;

  bool encoderEnabled = true;
  bool secondEncoderEnabled = false;
  String encoderMode = "single_volume_picker";
  uint8_t encoderSensitivity = 8;
  uint8_t encoderVolumeStep = 5;
  uint16_t encoderLongPressMs = 700;
  bool encoderAutoPlayStation = true;
  uint16_t encoderAutoPlayMs = 2500;

  bool mqttEnabled = false;
  String mqttHost;
  uint16_t mqttPort = 1883;
  String mqttUser;
  String mqttPassword;
  String mqttRootTopic = "simpleradio";

  bool streamRetryEnabled = true;
  uint16_t streamRetryMs = 5000;
  bool autoStart = false;
  String volumeCurve = "soft";
  bool monoOutput = false;
  String eqPresets = "[]";
  bool frontLedEnabled = false;
  bool frontLedRingEnabled = true;
  bool frontLedUseTheme = true;
  uint8_t frontLedBrightness = 128;
  String frontLedColor = "#a9f7bf";
  String frontLedType = FrontLedPolicy::name(FrontLedPolicy::defaultHardware().type);
  uint8_t frontLedCount = 1;
  uint8_t frontLedLogoCount = 0;
  int frontLedLogoDataPin = -1;
  struct ZoneLight {
    uint8_t brightness;
    FrontLedPolicy::LightMode mode = FrontLedPolicy::LightMode::Sync;
    String color = "#dca84f";
  };
  // Existing installations keep their dim clock and dark sleeping display.
  ZoneLight frontLedStandby{13, FrontLedPolicy::LightMode::Display};
  ZoneLight frontLedLogo{128}, frontLedLogoStandby{13};
  int frontLedDataPin = FrontLedPolicy::defaultHardware().dataPin;
  int frontLedRedPin = FRONT_RGB_R_PIN, frontLedGreenPin = FRONT_RGB_G_PIN, frontLedBluePin = FRONT_RGB_B_PIN;
  bool frontLedInverted = FRONT_RGB_INVERTED;
  String frontLedOrder = "GRB";
  bool frontLedVolumeEnabled = false;
  bool frontLedVolumeAlways = false;
  uint8_t frontLedStartPixel = 1;
  bool frontLedReverse = false;
  FrontLedPolicy::Hardware frontLedHardware() const;

private:
  const I18n::Pack* pendingLanguage = nullptr;
  AppConfig() = default;
  void writeLightSettings(JsonDocument& doc) const;
  bool readFrontLedHardware(const JsonDocument& doc, FrontLedPolicy::Hardware& hardware) const;
  bool validFrontLedVolume(const JsonDocument& doc) const;
  IrRemotePolicy::Banks irRemoteCodes{};
  void captureIrRemoteCodes(size_t profile);
  void restoreIrRemoteCodes(size_t profile);
};
