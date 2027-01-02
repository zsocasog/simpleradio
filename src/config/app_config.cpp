#include "app_config.h"
#include "../state/equalizer_json.h"
#include "../i18n/i18n.h"
#include "../artwork/artwork_json.h"

#include <LittleFS.h>
#include <time.h>
#include <atomic>
#include <mutex>
#include <esp_heap_caps.h>
#include "hardware_capabilities.h"
#include "../storage/atomic_file.h"
#include "../diagnostics/runtime_probe.h"

static const char* CONFIG_FILE = "/config.json";
static std::atomic<uint32_t> configurationRevision{1};
#if HAS_TOUCH
// The web editor replaces a String on a different task. Only read it on
// entering the EQ or after a configuration change, never while dragging.
static std::mutex eqPresetMutex;
void AppConfig::readEqPresets(JsonDocument& result) const {
  std::lock_guard<std::mutex> lock(eqPresetMutex);
  if (deserializeJson(result, eqPresets, DeserializationOption::NestingLimit(3))) result.clear();
}
#endif
// The display runs on another task. A pending setting can be visible for
// several flash operations before save() finishes. Publish the layout only
// after the write, so no flash erase interrupts a zoom started by this change.
static std::atomic<DisplayFooterMode> savedFooterMode{DisplayFooterMode::Spectrum};

DisplayFooterMode AppConfig::lcdFooterMode() const {
  return savedFooterMode.load(std::memory_order_acquire);
}

uint32_t AppConfig::revision() const {
  return configurationRevision.load(std::memory_order_acquire);
}

// Layout parsing is infrequent, bounded and PSRAM-only. It must not fragment
// the internal heap needed by the audio/image workers.
class IrLayoutAllocator final : public ArduinoJson::Allocator {
public:
  void* allocate(size_t bytes) override { return heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
  void deallocate(void* ptr) override { heap_caps_free(ptr); }
  void* reallocate(void* ptr, size_t bytes) override {
    const size_t previous = ptr ? heap_caps_get_allocated_size(ptr) : 0;
    void* result = heap_caps_realloc(ptr, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return !result && ptr && bytes && bytes <= previous ? ptr : result;
  }
};
static uint64_t AppConfig::* const irCodeMembers[] = {&AppConfig::irPrev, &AppConfig::irNext, &AppConfig::irToggle, &AppConfig::irVolUp, &AppConfig::irVolDown, &AppConfig::irMute, &AppConfig::irPower, &AppConfig::irUp, &AppConfig::irDown, &AppConfig::irLeft, &AppConfig::irRight, &AppConfig::irOk, &AppConfig::irList, &AppConfig::irBack, &AppConfig::irDigit0, &AppConfig::irDigit1, &AppConfig::irDigit2, &AppConfig::irDigit3, &AppConfig::irDigit4, &AppConfig::irDigit5, &AppConfig::irDigit6, &AppConfig::irDigit7, &AppConfig::irDigit8, &AppConfig::irDigit9, &AppConfig::irStar, &AppConfig::irHash, &AppConfig::irStation1, &AppConfig::irStation2, &AppConfig::irStation3, &AppConfig::irStation4, &AppConfig::irStation5};

void AppConfig::captureIrRemoteCodes(size_t profile) {
  for (size_t i = 0; i < IrRemotePolicy::ACTIONS.size(); ++i) irRemoteCodes[profile][i] = this->*irCodeMembers[i];
}
void AppConfig::restoreIrRemoteCodes(size_t profile) {
  for (size_t i = 0; i < IrRemotePolicy::ACTIONS.size(); ++i) this->*irCodeMembers[i] = irRemoteCodes[profile][i];
}

// An optional, bounded list in the same atomic config as the other settings.
static bool validEqPresets(const String& source) {
  if (!source.length() || source.length() > 2048) return false;
  IrLayoutAllocator allocator;
  JsonDocument presets(&allocator);
  if (deserializeJson(presets, source, DeserializationOption::NestingLimit(3)) ||
      !presets.is<JsonArray>() || presets.size() > 10) return false;
  size_t index = 0;
  for (JsonVariantConst entry : presets.as<JsonArrayConst>()) {
    GraphicEq::Bands bands;
    if (!entry.is<JsonObjectConst>() || entry.size() != 2 || !entry["name"].is<const char*>() ||
        !GraphicEq::readBands(entry["bands"], bands)) return false;
    const JsonString name = entry["name"].as<JsonString>();
    if (!name.size() || name.size() > 96 || name.c_str()[0] == ' ' || name.c_str()[name.size()-1] == ' ') return false;
    for (size_t j = 0; j < name.size(); ++j)
      if (static_cast<uint8_t>(name.c_str()[j]) < 32) return false;
    for (size_t j = 0; j < index; ++j)
      if (!strcasecmp(name.c_str(), presets[j]["name"].as<const char*>())) return false;
    ++index;
  }
  return true;
}

bool AppConfig::normalizeIrRemoteLayout(const String& source, String& normalized) {
  if (!source.length() || source.length() > IrRemotePolicy::MAX_CUSTOM_BYTES) return false;
  IrLayoutAllocator allocator;
  JsonDocument parsed(&allocator), clean(&allocator);
  if (deserializeJson(parsed, source, DeserializationOption::NestingLimit(4))) return false;
  if (!parsed.is<JsonObject>() || parsed["schemaVersion"] != 1 ||
      !parsed["name"].is<const char*>() || !parsed["columns"].is<int>() || !parsed["rows"].is<int>() ||
      !parsed["buttons"].is<JsonArray>()) return false;
  String name = parsed["name"].as<String>(); name.trim();
  const int columns = parsed["columns"], rows = parsed["rows"];
  JsonArrayConst buttons = parsed["buttons"].as<JsonArrayConst>();
  if (!name.length() || name.length() > 64 || columns < 1 || columns > IrRemotePolicy::MAX_COLUMNS ||
      rows < 1 || rows > IrRemotePolicy::MAX_ROWS || buttons.size() > IrRemotePolicy::MAX_BUTTONS) return false;
  bool cells[IrRemotePolicy::MAX_COLUMNS * IrRemotePolicy::MAX_ROWS] = {};
  bool usedActions[IrRemotePolicy::ACTIONS.size()] = {};
  bool ids[IrRemotePolicy::MAX_BUTTONS + 1] = {};
  clean["schemaVersion"] = 1; clean["name"] = name; clean["columns"] = columns; clean["rows"] = rows;
  JsonArray output = clean["buttons"].to<JsonArray>();
  for (JsonObjectConst button : buttons) {
    if (!button["id"].is<int>() || !button["row"].is<int>() || !button["column"].is<int>() ||
        !button["label"].is<const char*>() || !button["action"].is<const char*>() ||
        !button["shape"].is<const char*>() || !button["tone"].is<const char*>()) return false;
    int id = button["id"], row = button["row"], column = button["column"];
    const char* action = button["action"], *shape = button["shape"], *tone = button["tone"];
    const String label = button["label"].as<String>();
    int actionIndex = IrRemotePolicy::actionIndex(action);
    if (id < 1 || id > static_cast<int>(IrRemotePolicy::MAX_BUTTONS) || ids[id] || row < 0 || row >= rows ||
        column < 0 || column >= columns || cells[row * columns + column] || label.length() > 32 ||
        (action[0] && actionIndex < 0) || (actionIndex >= 0 && usedActions[actionIndex]) ||
        (strcmp(shape, "pill") && strcmp(shape, "round")) ||
        (strcmp(tone, "normal") && strcmp(tone, "light") && strcmp(tone, "power") && strcmp(tone, "accent"))) return false;
    ids[id] = true; cells[row * columns + column] = true;
    if (actionIndex >= 0) usedActions[actionIndex] = true;
    JsonObject item = output.add<JsonObject>();
    item["id"] = id; item["row"] = row; item["column"] = column; item["label"] = label;
    item["action"] = action; item["shape"] = shape; item["tone"] = tone;
  }
  if (clean.overflowed()) return false;
  String result;
  const size_t expected = measureJson(clean);
  if (serializeJson(clean, result) != expected || result.length() != expected ||
      !result.length() || result.length() > IrRemotePolicy::MAX_CUSTOM_BYTES) return false;
  normalized = std::move(result); return true;
}

bool AppConfig::validateIrRemoteCodeMap(const String& source) {
  if (!source.length() || source.length() > 2048) return false;
  IrLayoutAllocator allocator; JsonDocument codes(&allocator);
  if (deserializeJson(codes, source, DeserializationOption::NestingLimit(1)) || !codes.is<JsonObject>()) return false;
  for (JsonPairConst pair : codes.as<JsonObjectConst>()) {
    if (IrRemotePolicy::actionIndex(pair.key().c_str()) < 0 || !pair.value().is<const char*>() ||
        !IrRemotePolicy::validCode(pair.value().as<const char*>())) return false;
  }
  return !codes.overflowed();
}


static DisplayClockStyle parseClockStyle(const String& value) {
  return value == "analog" ? DisplayClockStyle::Analog : DisplayClockStyle::Digital;
}

static DisplayFooterMode parseFooterMode(const String& value) {
  if (value == "volume") return DisplayFooterMode::Volume;
  if (value == "off") return DisplayFooterMode::Off;
  if (value == "station") return DisplayFooterMode::Station;
  if (value == "datetime") return DisplayFooterMode::DateTime;
  if (value == "spectrum") return DisplayFooterMode::Spectrum;
  if (value == "controls") return DisplayFooterMode::Controls;
  return DisplayFooterMode::Vu;
}

static DisplayVuStyle parseVuStyle(const String& value) {
  if (value == "symmetric") return DisplayVuStyle::Symmetric;
  if (value == "classic") return DisplayVuStyle::Classic;
  return DisplayVuStyle::Bars;
}

static String normalizeVolumeCurve(const String& value) {
  if (value == "linear" || value == "log") return value;
  return "soft";
}

static String normalizeThemeAccent(const String& value) {
  if (value == "ruby") return "red";
  if (value == "amber" || value == "blue" || value == "cyan" || value == "red" || value == "custom") return value;
  return "green";
}

static bool isHexDigit(char c) {
  return (c >= '0' && c <= '9') ||
         (c >= 'a' && c <= 'f') ||
         (c >= 'A' && c <= 'F');
}

static bool validHexColor(const String& value) {
  if (value.length() != 7 || value[0] != '#') return false;
  for (uint8_t i = 1; i < 7; ++i) {
    if (!isHexDigit(value[i])) return false;
  }
  return true;
}

static String normalizeHexColor(String value) {
  value.trim();
  if (!validHexColor(value)) return "#a9f7bf";
  value.toLowerCase();
  return value;
}

struct LightKeys { const char *mode, *color, *brightness; bool allowDisplay = false; };
static constexpr LightKeys ringStandbyKeys{"frontLedStandbyMode", "frontLedStandbyColor", "frontLedStandbyBrightness", true};
static constexpr LightKeys logoKeys{"frontLedLogoMode", "frontLedLogoColor", "frontLedLogoBrightness"};
static constexpr LightKeys logoStandbyKeys{"frontLedLogoStandbyMode", "frontLedLogoStandbyColor", "frontLedLogoStandbyBrightness"};

static bool readZoneLight(const JsonDocument& doc, const LightKeys& keys, AppConfig::ZoneLight& light) {
  if (!doc[keys.mode].isUnbound()) {
    if (!doc[keys.mode].is<const char*>()) return false;
    light.mode = FrontLedPolicy::parseLightMode(doc[keys.mode].as<const char*>(), keys.allowDisplay);
    if (light.mode == FrontLedPolicy::LightMode::Invalid) return false;
  }
  if (!doc[keys.color].isUnbound()) {
    if (!doc[keys.color].is<const char*>()) return false;
    light.color = doc[keys.color].as<String>();
    light.color.trim();
    if (!validHexColor(light.color)) return false;
    light.color.toLowerCase();
  }
  if (!doc[keys.brightness].isUnbound()) {
    if (!doc[keys.brightness].is<uint8_t>()) return false;
    light.brightness = doc[keys.brightness].as<uint8_t>();
  }
  return true;
}

void AppConfig::writeLightSettings(JsonDocument& doc) const {
  doc["frontLedRingEnabled"] = frontLedRingEnabled;
  doc["frontLedLogoCount"] = frontLedLogoCount;
  doc["frontLedLogoDataPin"] = frontLedLogoDataPin;
  auto write = [&](const LightKeys& keys, const ZoneLight& light) {
    doc[keys.mode] = FrontLedPolicy::name(light.mode);
    doc[keys.color] = light.color;
    doc[keys.brightness] = light.brightness;
  };
  write(ringStandbyKeys, frontLedStandby);
  write(logoKeys, frontLedLogo);
  write(logoStandbyKeys, frontLedLogoStandby);
}

AppConfig& AppConfig::instance() {
  static AppConfig config;
  return config;
}

void AppConfig::applyTimeZone() const {
  const char* tz = timeZone.length() ? timeZone.c_str() : "CET-1CEST,M3.5.0/2,M10.5.0/3";
  setenv("TZ", tz, 1);
  tzset();
}

void AppConfig::load() {
  JsonDocument doc;
  readJsonWithBackup(CONFIG_FILE, doc);
  touchGuideSeen = doc["touchGuideSeen"] | false;
  I18n::begin(doc["language"] | "");
  doc.remove("language");  // An older OTA may have offered a different set of packs.
  // A saved broker configuration wins as a whole, including intentionally empty
  // credentials for an anonymous broker. Otherwise seed the initial form from
  // local build flags; supplying credentials does not enable MQTT by itself.
  String savedMqttHost = doc["mqttHost"] | "";
  savedMqttHost.trim();
  if (!savedMqttHost.length()) {
#ifdef MQTT_HOST
    doc["mqttHost"] = MQTT_HOST;
#endif
#ifdef MQTT_PORT
    doc["mqttPort"] = MQTT_PORT;
#endif
#ifdef MQTT_USER
    doc["mqttUser"] = MQTT_USER;
#endif
#ifdef MQTT_PASS
    doc["mqttPassword"] = MQTT_PASS;
#endif
#ifdef MQTT_ROOT_TOPIC
    doc["mqttRootTopic"] = MQTT_ROOT_TOPIC;
#endif
  }
  // applyJson also enforces the compiled hardware profile. Run it for an empty
  // document too, so first boot cannot expose impossible default states.
  FrontLedPolicy::Hardware savedLed;
  // Old profiles used the board LED as the default data or PWM pin. Preserve
  // the counts and preferences, but never silently move a live output to a new pin.
  const auto savedType = FrontLedPolicy::parseType(doc["frontLedType"] | frontLedType.c_str());
  bool needsWiring = false;
  for (const char* key : {"frontLedDataPin", "frontLedLogoDataPin", "frontLedRedPin", "frontLedGreenPin", "frontLedBluePin"}) {
    if (!FrontLedPolicy::boardLedPin(doc[key] | -1)) continue;
    const bool pixelPin = !strcmp(key, "frontLedDataPin") || !strcmp(key, "frontLedLogoDataPin");
    if (savedType == (pixelPin ? FrontLedPolicy::Type::NeoPixel : FrontLedPolicy::Type::Pwm)) needsWiring = true;
    doc[key] = -1;
  }
  if (needsWiring) {
    doc["frontLedType"] = "none";
    doc["frontLedEnabled"] = false;
    Serial.println("[led] board RGB pin reserved; select external LED wiring");
  }
  // Recover a malformed optional zone independently of the existing ring.
  bool validLed = readFrontLedHardware(doc, savedLed);
  if (!validLed && !doc["frontLedLogoCount"].isUnbound() && (doc["frontLedLogoDataPin"] | -1) == -1) {
    doc.remove("frontLedLogoCount");
    validLed = readFrontLedHardware(doc, savedLed);
  }
  if (!doc["frontLedRingEnabled"].is<bool>()) doc.remove("frontLedRingEnabled");
  for (const auto& keys : {ringStandbyKeys, logoKeys, logoStandbyKeys}) {
    ZoneLight light{0};
    if (!readZoneLight(doc, keys, light)) {
      doc.remove(keys.mode); doc.remove(keys.color); doc.remove(keys.brightness);
    }
  }
  if (!validLed) {
    // A changed hardware profile must not discard otherwise valid settings.
    for (const char* key : {"frontLedType", "frontLedCount", "frontLedLogoCount", "frontLedLogoDataPin", "frontLedDataPin", "frontLedRedPin",
                           "frontLedGreenPin", "frontLedBluePin", "frontLedInverted", "frontLedOrder"}) doc.remove(key);
    frontLedType = "none"; frontLedDataPin = frontLedRedPin = frontLedGreenPin = frontLedBluePin = -1;
    doc["frontLedEnabled"] = false;
    Serial.println("[led] saved hardware invalid; LED disabled, other settings preserved");
  }
  if (!doc["frontLedVolumeAlways"].is<bool>()) doc.remove("frontLedVolumeAlways");
  if (!validFrontLedVolume(doc)) {
    frontLedVolumeEnabled = false; frontLedStartPixel = 1; frontLedReverse = false;
    doc.remove("frontLedVolumeEnabled"); doc.remove("frontLedStartPixel"); doc.remove("frontLedReverse");
  }
  if (!doc["eqPresets"].isUnbound() && !validEqPresets(doc["eqPresets"].as<String>())) doc.remove("eqPresets");
  if (!applyJson(doc)) {
    // A damaged optional layout must not discard WiFi-independent settings or
    // the previously taught legacy IR codes.
    doc.remove("irRemoteCustom"); doc.remove("irRemoteProfile"); doc.remove("irRemoteCodeMap");
    applyJson(doc);
  }
  savedFooterMode.store(displayFooterModeId, std::memory_order_release);
}

bool AppConfig::save() {
  const I18n::Pack& language = pendingLanguage ? *pendingLanguage : I18n::active();
  pendingLanguage = nullptr;
  SR_PERF_SPAN(ConfigSave);
  SR_ACTIVITY(SettingsSave);
  const int profile = IrRemotePolicy::profileIndex(irRemoteProfile.c_str());
  captureIrRemoteCodes(profile >= 0 ? profile : 0);
  ArtworkJson::Allocator jsonAllocator;
  JsonDocument doc(&jsonAllocator);
  doc["language"] = language.strings.LANGUAGE_CODE;
  doc["irRemoteProfile"] = irRemoteProfile;
  doc["irRemoteCustom"] = irRemoteCustom;
  for (size_t p = 0; p < IrRemotePolicy::PROFILES.size(); ++p) {
    JsonObject bank = doc["irProfiles"][IrRemotePolicy::PROFILES[p].data()].to<JsonObject>();
    for (size_t i = 0; i < IrRemotePolicy::ACTIONS.size(); ++i) {
      if (irRemoteCodes[p][i]) bank[IrRemotePolicy::ACTIONS[i].data()] = String(irRemoteCodes[p][i]);
    }
  }
  doc["displayInvert"] = displayInvert;
  doc["brightness"] = brightness;
  doc["touchDoubleTapMs"] = touchDoubleTapMs;
  doc["displayIdleEnabled"] = displayIdleEnabled;
  doc["displayIdleBlank"] = displayIdleBlank;
  doc["displayIdleSeconds"] = displayIdleSeconds;
  doc["displayIdleBrightness"] = displayIdleBrightness;
  doc["displayClockEnabled"] = displayClockEnabled;
  doc["displayClockStyle"] = displayClockStyle;
  const auto nextFooterMode = displayFooterModeId;
  doc["displayFooterMode"] = displayFooterMode;
  doc["touchGuideSeen"] = touchGuideSeen;
  doc["displayArtworkMode"] = displayArtworkMode;
  doc["displayVuStyle"] = displayVuStyle;
  doc["themeAccent"] = themeAccent;
  doc["themeCustomColor"] = themeCustomColor;
  doc["timeZone"] = timeZone;
  doc["autoBrightness"] = autoBrightness;
  doc["solarBrightness"] = solarBrightness;
  doc["solarLatitudeE2"] = solarLatitudeE2;
  doc["solarLongitudeE2"] = solarLongitudeE2;
  doc["monoOutput"] = monoOutput;
  doc["eqPresets"] = eqPresets;
  doc["dayBrightness"] = dayBrightness;
  doc["nightBrightness"] = nightBrightness;
  doc["dayStartMinute"] = dayStartMinute;
  doc["nightStartMinute"] = nightStartMinute;
  doc["irEnabled"] = irEnabled;
  doc["irSensitivity"] = irSensitivity;
  doc["irActionLearning"] = irActionLearning;
  doc["irPrev"] = String(irPrev);
  doc["irNext"] = String(irNext);
  doc["irToggle"] = String(irToggle);
  doc["irVolUp"] = String(irVolUp);
  doc["irVolDown"] = String(irVolDown);
  doc["irMute"] = String(irMute);
  doc["irPower"] = String(irPower);
  doc["irUp"] = String(irUp);
  doc["irDown"] = String(irDown);
  doc["irLeft"] = String(irLeft);
  doc["irRight"] = String(irRight);
  doc["irOk"] = String(irOk);
  doc["irList"] = String(irList);
  doc["irBack"] = String(irBack);
  doc["irDigit0"] = String(irDigit0);
  doc["irDigit1"] = String(irDigit1);
  doc["irDigit2"] = String(irDigit2);
  doc["irDigit3"] = String(irDigit3);
  doc["irDigit4"] = String(irDigit4);
  doc["irDigit5"] = String(irDigit5);
  doc["irDigit6"] = String(irDigit6);
  doc["irDigit7"] = String(irDigit7);
  doc["irDigit8"] = String(irDigit8);
  doc["irDigit9"] = String(irDigit9);
  doc["irStar"] = String(irStar);
  doc["irHash"] = String(irHash);
  doc["irStation1"] = String(irStation1);
  doc["irStation2"] = String(irStation2);
  doc["irStation3"] = String(irStation3);
  doc["irStation4"] = String(irStation4);
  doc["irStation5"] = String(irStation5);
  doc["encoderEnabled"] = encoderEnabled;
  doc["secondEncoderEnabled"] = secondEncoderEnabled;
  doc["encoderMode"] = encoderMode;
  doc["encoderSensitivity"] = encoderSensitivity;
  doc["encoderVolumeStep"] = encoderVolumeStep;
  doc["encoderLongPressMs"] = encoderLongPressMs;
  doc["encoderAutoPlayStation"] = encoderAutoPlayStation;
  doc["encoderAutoPlayMs"] = encoderAutoPlayMs;
  doc["mqttEnabled"] = mqttEnabled;
  doc["mqttHost"] = mqttHost;
  doc["mqttPort"] = mqttPort;
  doc["mqttUser"] = mqttUser;
  doc["mqttPassword"] = mqttPassword;
  doc["mqttRootTopic"] = mqttRootTopic;
  doc["streamRetryEnabled"] = streamRetryEnabled;
  doc["streamRetryMs"] = streamRetryMs;
  doc["autoStart"] = autoStart;
  doc["volumeCurve"] = volumeCurve;
  doc["frontLedEnabled"] = frontLedEnabled;
  doc["frontLedUseTheme"] = frontLedUseTheme;
  doc["frontLedBrightness"] = frontLedBrightness;
  doc["frontLedColor"] = frontLedColor;
  doc["frontLedType"] = frontLedType;
  doc["frontLedCount"] = frontLedCount;
  doc["frontLedDataPin"] = frontLedDataPin;
  doc["frontLedRedPin"] = frontLedRedPin;
  doc["frontLedGreenPin"] = frontLedGreenPin;
  doc["frontLedBluePin"] = frontLedBluePin;
  doc["frontLedInverted"] = frontLedInverted;
  doc["frontLedOrder"] = frontLedOrder;
  doc["frontLedVolumeEnabled"] = frontLedVolumeEnabled;
  doc["frontLedVolumeAlways"] = frontLedVolumeAlways;
  doc["frontLedStartPixel"] = frontLedStartPixel;
  doc["frontLedReverse"] = frontLedReverse;
  writeLightSettings(doc);

  if (doc.overflowed()) return false; // Never replace settings with a partial document.
  if (!writeJsonAtomic(CONFIG_FILE, doc, true)) return false;
  I18n::select(language);
  savedFooterMode.store(nextFooterMode, std::memory_order_release);
  configurationRevision.fetch_add(1, std::memory_order_release);
  return true;
}

bool AppConfig::saveLanguage(const I18n::Pack& language) {
  pendingLanguage = &language;
  return save();
}

void AppConfig::writeLanguageOptions(JsonDocument& doc) {
  doc["language"] = I18n::current().LANGUAGE_CODE;
  JsonArray languages = doc["availableLanguages"].to<JsonArray>();
  for (size_t i = 0; i < I18n::count(); ++i) {
    if (const auto* pack = I18n::installed(i)) {
      JsonObject entry = languages.add<JsonObject>();
      entry["code"] = pack->strings.LANGUAGE_CODE;
      entry["name"] = pack->strings.LANGUAGE_NAME;
    }
  }
}

String AppConfig::toJson() const {
  SR_PERF_SPAN(ConfigJson);
  ArtworkJson::Allocator jsonAllocator;
  JsonDocument doc(&jsonAllocator);
  doc["configurationRevision"] = revision();
  writeLanguageOptions(doc);
  doc["irRemoteProfilesVersion"] = 1;
  doc["irRemoteProfile"] = irRemoteProfile;
  doc["irRemoteCustom"] = irRemoteCustom;
  doc["displayInvert"] = displayInvert;
  doc["brightness"] = brightness;
  doc["touchDoubleTapMs"] = touchDoubleTapMs;
  doc["displayIdleEnabled"] = displayIdleEnabled;
  doc["displayIdleBlank"] = displayIdleBlank;
  doc["displayIdleSeconds"] = displayIdleSeconds;
  doc["displayIdleBrightness"] = displayIdleBrightness;
  doc["displayClockEnabled"] = displayClockEnabled;
  doc["displayClockStyle"] = displayClockStyle;
  doc["displayFooterMode"] = displayFooterMode;
  doc["displayArtworkMode"] = displayArtworkMode;
  doc["displayVuStyle"] = displayVuStyle;
  doc["themeAccent"] = themeAccent;
  doc["themeCustomColor"] = themeCustomColor;
  doc["timeZone"] = timeZone;
  doc["autoBrightness"] = autoBrightness;
  doc["solarBrightness"] = solarBrightness;
  doc["solarLatitudeE2"] = solarLatitudeE2;
  doc["solarLongitudeE2"] = solarLongitudeE2;
  doc["monoOutput"] = monoOutput;
  doc["eqPresets"] = eqPresets;
  doc["dayBrightness"] = dayBrightness;
  doc["nightBrightness"] = nightBrightness;
  doc["dayStartMinute"] = dayStartMinute;
  doc["nightStartMinute"] = nightStartMinute;
  doc["irEnabled"] = irEnabled;
  doc["irSensitivity"] = irSensitivity;
  doc["irActionLearning"] = irActionLearning;
  doc["irPrev"] = String(irPrev);
  doc["irNext"] = String(irNext);
  doc["irToggle"] = String(irToggle);
  doc["irVolUp"] = String(irVolUp);
  doc["irVolDown"] = String(irVolDown);
  doc["irMute"] = String(irMute);
  doc["irPower"] = String(irPower);
  doc["irUp"] = String(irUp);
  doc["irDown"] = String(irDown);
  doc["irLeft"] = String(irLeft);
  doc["irRight"] = String(irRight);
  doc["irOk"] = String(irOk);
  doc["irList"] = String(irList);
  doc["irBack"] = String(irBack);
  doc["irDigit0"] = String(irDigit0);
  doc["irDigit1"] = String(irDigit1);
  doc["irDigit2"] = String(irDigit2);
  doc["irDigit3"] = String(irDigit3);
  doc["irDigit4"] = String(irDigit4);
  doc["irDigit5"] = String(irDigit5);
  doc["irDigit6"] = String(irDigit6);
  doc["irDigit7"] = String(irDigit7);
  doc["irDigit8"] = String(irDigit8);
  doc["irDigit9"] = String(irDigit9);
  doc["irStar"] = String(irStar);
  doc["irHash"] = String(irHash);
  doc["irStation1"] = String(irStation1);
  doc["irStation2"] = String(irStation2);
  doc["irStation3"] = String(irStation3);
  doc["irStation4"] = String(irStation4);
  doc["irStation5"] = String(irStation5);
  doc["encoderEnabled"] = encoderEnabled;
  doc["secondEncoderEnabled"] = secondEncoderEnabled;
  doc["encoderMode"] = encoderMode;
  doc["encoderSensitivity"] = encoderSensitivity;
  doc["encoderVolumeStep"] = encoderVolumeStep;
  doc["encoderLongPressMs"] = encoderLongPressMs;
  doc["encoderAutoPlayStation"] = encoderAutoPlayStation;
  doc["encoderAutoPlayMs"] = encoderAutoPlayMs;
  doc["mqttEnabled"] = mqttEnabled;
  doc["mqttHost"] = mqttHost;
  doc["mqttPort"] = mqttPort;
  doc["mqttUser"] = mqttUser;
  doc["mqttPassword"] = mqttPassword;
  doc["mqttRootTopic"] = mqttRootTopic;
  doc["streamRetryEnabled"] = streamRetryEnabled;
  doc["streamRetryMs"] = streamRetryMs;
  doc["autoStart"] = autoStart;
  doc["volumeCurve"] = volumeCurve;
  doc["frontLedEnabled"] = frontLedEnabled;
  doc["frontLedUseTheme"] = frontLedUseTheme;
  doc["frontLedBrightness"] = frontLedBrightness;
  doc["frontLedColor"] = frontLedColor;
  doc["frontLedType"] = frontLedType;
  doc["frontLedCount"] = frontLedCount;
  doc["frontLedDataPin"] = frontLedDataPin;
  doc["frontLedRedPin"] = frontLedRedPin;
  doc["frontLedGreenPin"] = frontLedGreenPin;
  doc["frontLedBluePin"] = frontLedBluePin;
  doc["frontLedInverted"] = frontLedInverted;
  doc["frontLedOrder"] = frontLedOrder;
  doc["frontLedVolumeEnabled"] = frontLedVolumeEnabled;
  doc["frontLedVolumeAlways"] = frontLedVolumeAlways;
  doc["frontLedStartPixel"] = frontLedStartPixel;
  doc["frontLedReverse"] = frontLedReverse;
  writeLightSettings(doc);

  String out;
  serializeJson(doc, out);
  return out;
}

FrontLedPolicy::Hardware AppConfig::frontLedHardware() const {
  FrontLedPolicy::Hardware hw;
  hw.type = FrontLedPolicy::parseType(frontLedType.c_str()); hw.count = frontLedCount;
  hw.logoCount = frontLedLogoCount;
  hw.logoDataPin = frontLedLogoDataPin;
  hw.dataPin = frontLedDataPin; hw.redPin = frontLedRedPin; hw.greenPin = frontLedGreenPin; hw.bluePin = frontLedBluePin;
  hw.inverted = frontLedInverted; hw.order = FrontLedPolicy::parseOrder(frontLedOrder.c_str());
  return hw;
}

bool AppConfig::readFrontLedHardware(const JsonDocument& doc, FrontLedPolicy::Hardware& hw) const {
  hw = frontLedHardware();
  if (!doc["frontLedType"].isUnbound()) {
    if (!doc["frontLedType"].is<const char*>()) return false;
    hw.type = FrontLedPolicy::parseType(doc["frontLedType"].as<const char*>());
  }
  if (!doc["frontLedOrder"].isUnbound()) {
    if (!doc["frontLedOrder"].is<const char*>()) return false;
    hw.order = FrontLedPolicy::parseOrder(doc["frontLedOrder"].as<const char*>());
  }
  auto integer = [&](const char* key, int& field) {
    if (doc[key].isUnbound()) return true;
    if (!doc[key].is<int>()) return false;
    field = doc[key].as<int>(); return true;
  };
  if (!integer("frontLedCount", hw.count) || !integer("frontLedLogoCount", hw.logoCount) ||
      !integer("frontLedDataPin", hw.dataPin) || !integer("frontLedLogoDataPin", hw.logoDataPin) ||
      !integer("frontLedRedPin", hw.redPin) || !integer("frontLedGreenPin", hw.greenPin) ||
      !integer("frontLedBluePin", hw.bluePin)) return false;
  if (!doc["frontLedInverted"].isUnbound()) {
    if (!doc["frontLedInverted"].is<bool>()) return false;
    hw.inverted = doc["frontLedInverted"].as<bool>();
  }
  return FrontLedPolicy::valid(hw);
}

bool AppConfig::validFrontLedVolume(const JsonDocument& doc) const {
  for (const char* key : {"frontLedVolumeEnabled", "frontLedVolumeAlways", "frontLedReverse"}) {
    if (!doc[key].isUnbound() && !doc[key].is<bool>()) return false;
  }
  return doc["frontLedStartPixel"].isUnbound() ||
    (doc["frontLedStartPixel"].is<int>() && FrontLedPolicy::validStart(doc["frontLedStartPixel"].as<int>()));
}

bool AppConfig::applyJson(const JsonDocument& doc) {
  if (!doc["eqPresets"].isUnbound() &&
      (!doc["eqPresets"].is<const char*>() || !validEqPresets(doc["eqPresets"].as<String>()))) return false;
  const I18n::Pack* language = I18n::find(doc["language"].as<const char*>());
  if (!doc["language"].isUnbound() && !language) return false;
  if (!validFrontLedVolume(doc)) return false;
  if (!doc["frontLedRingEnabled"].isUnbound() && !doc["frontLedRingEnabled"].is<bool>()) return false;
  ZoneLight standby = frontLedStandby, logo = frontLedLogo, standbyLogo = frontLedLogoStandby;
  if (!readZoneLight(doc, ringStandbyKeys, standby) || !readZoneLight(doc, logoKeys, logo) ||
      !readZoneLight(doc, logoStandbyKeys, standbyLogo)) return false;
  FrontLedPolicy::Hardware ledHardware;
  if (!readFrontLedHardware(doc, ledHardware)) return false;
  IrLayoutAllocator codeAllocator;
  JsonDocument incomingCodes(&codeAllocator);
  String custom;
  if (doc["irRemoteCustom"].is<const char*>() && doc["irRemoteCustom"].as<String>().length() &&
      !normalizeIrRemoteLayout(doc["irRemoteCustom"].as<String>(), custom)) return false;
  if (doc["irRemoteProfile"].is<const char*>() &&
      IrRemotePolicy::profileIndex(doc["irRemoteProfile"].as<const char*>()) < 0) return false;
  const char* requestedProfile = doc["irRemoteProfile"] | irRemoteProfile.c_str();
  if (strcmp(requestedProfile, "custom") == 0 && !custom.length() && !irRemoteCustom.length()) return false;
  if (doc["irRemoteCodeMap"].is<const char*>() &&
      !validateIrRemoteCodeMap(doc["irRemoteCodeMap"].as<String>())) return false;
  if (doc["irRemoteCodeMap"].is<const char*>() &&
      deserializeJson(incomingCodes, doc["irRemoteCodeMap"].as<String>(), DeserializationOption::NestingLimit(1))) return false;
  const int oldProfile = IrRemotePolicy::profileIndex(irRemoteProfile.c_str());
  pendingLanguage = language;

  if (doc["displayInvert"].is<bool>()) displayInvert = doc["displayInvert"];
  if (doc["brightness"].is<int>()) brightness = constrain(doc["brightness"].as<int>(), 0, 255);
  if (doc["touchDoubleTapMs"].is<int>()) {
    const int ms = constrain(doc["touchDoubleTapMs"].as<int>(), 160, 500);
    touchDoubleTapMs = ((ms + 5) / 10) * 10;
  }
  if (doc["displayIdleEnabled"].is<bool>()) displayIdleEnabled = doc["displayIdleEnabled"];
  if (doc["displayIdleBlank"].is<bool>()) displayIdleBlank = doc["displayIdleBlank"];
  if (doc["displayIdleSeconds"].is<int>()) displayIdleSeconds = constrain(doc["displayIdleSeconds"].as<int>(), 10, 3600);
  if (doc["displayIdleBrightness"].is<int>()) displayIdleBrightness = constrain(doc["displayIdleBrightness"].as<int>(), 0, 255);
  if (doc["displayClockEnabled"].is<bool>()) displayClockEnabled = doc["displayClockEnabled"];
  if (doc["displayClockStyle"].is<const char*>()) {
    displayClockStyle = doc["displayClockStyle"].as<String>();
    if (displayClockStyle != "analog") displayClockStyle = "digital";
    displayClockStyleId = parseClockStyle(displayClockStyle);
  }
  if (doc["displayFooterMode"].is<const char*>()) {
    displayFooterMode = doc["displayFooterMode"].as<String>();
    if (displayFooterMode != "volume" && displayFooterMode != "off" &&
        displayFooterMode != "station" && displayFooterMode != "datetime" &&
        displayFooterMode != "vu" && displayFooterMode != "spectrum" && displayFooterMode != "controls") {
      displayFooterMode = "volume";
    }
    displayFooterModeId = parseFooterMode(displayFooterMode);
  }
  if (doc["displayArtworkMode"].is<const char*>()) {
    displayArtworkMode = doc["displayArtworkMode"].as<String>();
    if (displayArtworkMode != "album") displayArtworkMode = "logo";
  }
  if (doc["displayVuStyle"].is<const char*>()) {
    displayVuStyle = doc["displayVuStyle"].as<String>();
    if (displayVuStyle != "symmetric" && displayVuStyle != "classic" && displayVuStyle != "bars") {
      displayVuStyle = "bars";
    }
    displayVuStyleId = parseVuStyle(displayVuStyle);
  }
  if (doc["themeAccent"].is<const char*>()) themeAccent = normalizeThemeAccent(doc["themeAccent"].as<String>());
  if (doc["themeCustomColor"].is<const char*>()) themeCustomColor = normalizeHexColor(doc["themeCustomColor"].as<String>());
  if (doc["timeZone"].is<const char*>()) {
    timeZone = doc["timeZone"].as<String>();
    if (!timeZone.length() || timeZone.length() > 96) {
      timeZone = "CET-1CEST,M3.5.0/2,M10.5.0/3";
    }
  }
  if (doc["autoBrightness"].is<bool>()) autoBrightness = doc["autoBrightness"];
  if (doc["solarBrightness"].is<bool>()) solarBrightness = doc["solarBrightness"];
  if (doc["solarLatitudeE2"].is<int16_t>() && abs(doc["solarLatitudeE2"].as<int>()) <= 9000)
    solarLatitudeE2 = doc["solarLatitudeE2"];
  if (doc["solarLongitudeE2"].is<int16_t>() && abs(doc["solarLongitudeE2"].as<int>()) <= 18000)
    solarLongitudeE2 = doc["solarLongitudeE2"];
  if (doc["monoOutput"].is<bool>()) monoOutput = doc["monoOutput"];
  if (doc["eqPresets"].is<const char*>()) {
#if HAS_TOUCH
    std::lock_guard<std::mutex> lock(eqPresetMutex);
#endif
    eqPresets = doc["eqPresets"].as<String>();
  }
  if (doc["dayBrightness"].is<int>()) dayBrightness = constrain(doc["dayBrightness"].as<int>(), 0, 255);
  if (doc["nightBrightness"].is<int>()) nightBrightness = constrain(doc["nightBrightness"].as<int>(), 0, 255);
  if (doc["dayStartMinute"].is<int>()) dayStartMinute = constrain(doc["dayStartMinute"].as<int>(), 0, 1439);
  if (doc["nightStartMinute"].is<int>()) nightStartMinute = constrain(doc["nightStartMinute"].as<int>(), 0, 1439);

  if (doc["irEnabled"].is<bool>()) irEnabled = doc["irEnabled"];
  if (doc["irSensitivity"].is<int>()) irSensitivity = constrain(doc["irSensitivity"].as<int>(), 15, 60);
  if (doc["irActionLearning"].is<const char*>()) irActionLearning = doc["irActionLearning"].as<String>();
  if (doc["irPrev"].is<const char*>()) irPrev = strtoull(doc["irPrev"], nullptr, 10);
  if (doc["irNext"].is<const char*>()) irNext = strtoull(doc["irNext"], nullptr, 10);
  if (doc["irToggle"].is<const char*>()) irToggle = strtoull(doc["irToggle"], nullptr, 10);
  if (doc["irVolUp"].is<const char*>()) irVolUp = strtoull(doc["irVolUp"], nullptr, 10);
  if (doc["irVolDown"].is<const char*>()) irVolDown = strtoull(doc["irVolDown"], nullptr, 10);
  if (doc["irMute"].is<const char*>()) irMute = strtoull(doc["irMute"], nullptr, 10);
  if (doc["irPower"].is<const char*>()) irPower = strtoull(doc["irPower"], nullptr, 10);
  if (doc["irUp"].is<const char*>()) irUp = strtoull(doc["irUp"], nullptr, 10);
  if (doc["irDown"].is<const char*>()) irDown = strtoull(doc["irDown"], nullptr, 10);
  if (doc["irLeft"].is<const char*>()) irLeft = strtoull(doc["irLeft"], nullptr, 10);
  if (doc["irRight"].is<const char*>()) irRight = strtoull(doc["irRight"], nullptr, 10);
  if (doc["irOk"].is<const char*>()) irOk = strtoull(doc["irOk"], nullptr, 10);
  if (doc["irList"].is<const char*>()) irList = strtoull(doc["irList"], nullptr, 10);
  if (doc["irBack"].is<const char*>()) irBack = strtoull(doc["irBack"], nullptr, 10);
  if (doc["irDigit0"].is<const char*>()) irDigit0 = strtoull(doc["irDigit0"], nullptr, 10);
  if (doc["irDigit1"].is<const char*>()) irDigit1 = strtoull(doc["irDigit1"], nullptr, 10);
  if (doc["irDigit2"].is<const char*>()) irDigit2 = strtoull(doc["irDigit2"], nullptr, 10);
  if (doc["irDigit3"].is<const char*>()) irDigit3 = strtoull(doc["irDigit3"], nullptr, 10);
  if (doc["irDigit4"].is<const char*>()) irDigit4 = strtoull(doc["irDigit4"], nullptr, 10);
  if (doc["irDigit5"].is<const char*>()) irDigit5 = strtoull(doc["irDigit5"], nullptr, 10);
  if (doc["irDigit6"].is<const char*>()) irDigit6 = strtoull(doc["irDigit6"], nullptr, 10);
  if (doc["irDigit7"].is<const char*>()) irDigit7 = strtoull(doc["irDigit7"], nullptr, 10);
  if (doc["irDigit8"].is<const char*>()) irDigit8 = strtoull(doc["irDigit8"], nullptr, 10);
  if (doc["irDigit9"].is<const char*>()) irDigit9 = strtoull(doc["irDigit9"], nullptr, 10);
  if (doc["irStar"].is<const char*>()) irStar = strtoull(doc["irStar"], nullptr, 10);
  if (doc["irHash"].is<const char*>()) irHash = strtoull(doc["irHash"], nullptr, 10);
  if (doc["irStation1"].is<const char*>()) irStation1 = strtoull(doc["irStation1"], nullptr, 10);
  if (doc["irStation2"].is<const char*>()) irStation2 = strtoull(doc["irStation2"], nullptr, 10);
  if (doc["irStation3"].is<const char*>()) irStation3 = strtoull(doc["irStation3"], nullptr, 10);
  if (doc["irStation4"].is<const char*>()) irStation4 = strtoull(doc["irStation4"], nullptr, 10);
  if (doc["irStation5"].is<const char*>()) irStation5 = strtoull(doc["irStation5"], nullptr, 10);

  captureIrRemoteCodes(oldProfile >= 0 ? oldProfile : 0);
  if (doc["irProfiles"].is<JsonObjectConst>()) {
    for (size_t p = 0; p < IrRemotePolicy::PROFILES.size(); ++p) {
      JsonObjectConst bank = doc["irProfiles"][IrRemotePolicy::PROFILES[p].data()].as<JsonObjectConst>();
      if (bank.isNull()) continue;
      for (size_t i = 0; i < IrRemotePolicy::ACTIONS.size(); ++i) {
        const char* code = bank[IrRemotePolicy::ACTIONS[i].data()] | "0";
        irRemoteCodes[p][i] = IrRemotePolicy::validCode(code) ? strtoull(code, nullptr, 10) : 0;
      }
    }
  }
  if (doc["irRemoteProfile"].is<const char*>()) irRemoteProfile = doc["irRemoteProfile"].as<String>();
  if (custom.length()) irRemoteCustom = std::move(custom);
  const int nextProfile = IrRemotePolicy::profileIndex(irRemoteProfile.c_str());
  if (nextProfile != oldProfile || doc["irProfiles"].is<JsonObjectConst>()) {
    restoreIrRemoteCodes(nextProfile >= 0 ? nextProfile : 0);
    irActionLearning = "";
  }
  if (doc["irRemoteCodeMap"].is<const char*>()) {
    for (size_t i = 0; i < IrRemotePolicy::ACTIONS.size(); ++i) {
      const char* code = incomingCodes[IrRemotePolicy::ACTIONS[i].data()] | "0";
      this->*irCodeMembers[i] = strtoull(code, nullptr, 10);
    }
    captureIrRemoteCodes(nextProfile >= 0 ? nextProfile : 0);
    irActionLearning = "";
  }

  if (doc["encoderEnabled"].is<bool>()) encoderEnabled = doc["encoderEnabled"];
  if (doc["secondEncoderEnabled"].is<bool>()) secondEncoderEnabled = doc["secondEncoderEnabled"];
  if (doc["encoderMode"].is<const char*>()) encoderMode = doc["encoderMode"].as<String>();
  if (doc["encoderSensitivity"].is<int>()) encoderSensitivity = constrain(doc["encoderSensitivity"].as<int>(), 1, 8);
  if (doc["encoderVolumeStep"].is<int>()) encoderVolumeStep = constrain(doc["encoderVolumeStep"].as<int>(), 1, 10);
  if (doc["encoderLongPressMs"].is<int>()) encoderLongPressMs = constrain(doc["encoderLongPressMs"].as<int>(), 300, 3000);
  if (doc["encoderAutoPlayStation"].is<bool>()) encoderAutoPlayStation = doc["encoderAutoPlayStation"];
  if (doc["encoderAutoPlayMs"].is<int>()) encoderAutoPlayMs = constrain(doc["encoderAutoPlayMs"].as<int>(), 300, 10000);

  if (doc["mqttEnabled"].is<bool>()) mqttEnabled = doc["mqttEnabled"];
  if (doc["mqttHost"].is<const char*>()) mqttHost = doc["mqttHost"].as<String>();
  if (doc["mqttPort"].is<int>()) mqttPort = constrain(doc["mqttPort"].as<int>(), 1, 65535);
  if (doc["mqttUser"].is<const char*>()) mqttUser = doc["mqttUser"].as<String>();
  if (doc["mqttPassword"].is<const char*>()) mqttPassword = doc["mqttPassword"].as<String>();
  if (doc["mqttRootTopic"].is<const char*>()) mqttRootTopic = doc["mqttRootTopic"].as<String>();

  if (doc["streamRetryEnabled"].is<bool>()) streamRetryEnabled = doc["streamRetryEnabled"];
  if (doc["streamRetryMs"].is<int>()) streamRetryMs = constrain(doc["streamRetryMs"].as<int>(), 1000, 60000);
  if (doc["autoStart"].is<bool>()) autoStart = doc["autoStart"];
  if (doc["volumeCurve"].is<const char*>()) volumeCurve = normalizeVolumeCurve(doc["volumeCurve"].as<String>());
  if (doc["frontLedEnabled"].is<bool>()) frontLedEnabled = doc["frontLedEnabled"];
  if (doc["frontLedUseTheme"].is<bool>()) frontLedUseTheme = doc["frontLedUseTheme"];
  if (doc["frontLedBrightness"].is<int>()) frontLedBrightness = constrain(doc["frontLedBrightness"].as<int>(), 0, 255);
  if (doc["frontLedRingEnabled"].is<bool>()) frontLedRingEnabled = doc["frontLedRingEnabled"];
  frontLedStandby = standby;
  if (doc["frontLedColor"].is<const char*>()) frontLedColor = normalizeHexColor(doc["frontLedColor"].as<String>());

  // Runtime preferences can only enable hardware that exists in this build.
  // This also normalizes stale config.json values after a hardware profile
  // change, so an unavailable second encoder cannot alter encoder 1 behavior.
  if (!HardwareCapabilities::irAvailable) {
    irEnabled = false;
    irActionLearning = "";
  }
  if (!HardwareCapabilities::encoder1Available) encoderEnabled = false;
  if (!HardwareCapabilities::encoder2Available) secondEncoderEnabled = false;
  if (!encoderEnabled) secondEncoderEnabled = false;
  encoderMode = secondEncoderEnabled ? "dual_volume_station" : "single_volume_picker";
  frontLedType = FrontLedPolicy::name(ledHardware.type); frontLedCount = ledHardware.count;
  frontLedLogoCount = ledHardware.logoCount;
  frontLedLogoDataPin = ledHardware.logoDataPin;
  frontLedLogo = logo;
  frontLedLogoStandby = standbyLogo;
  frontLedDataPin = ledHardware.dataPin; frontLedRedPin = ledHardware.redPin;
  frontLedGreenPin = ledHardware.greenPin; frontLedBluePin = ledHardware.bluePin;
  frontLedInverted = ledHardware.inverted; frontLedOrder = FrontLedPolicy::name(ledHardware.order);
  if (doc["frontLedVolumeEnabled"].is<bool>()) frontLedVolumeEnabled = doc["frontLedVolumeEnabled"];
  if (doc["frontLedVolumeAlways"].is<bool>()) frontLedVolumeAlways = doc["frontLedVolumeAlways"];
  if (doc["frontLedReverse"].is<bool>()) frontLedReverse = doc["frontLedReverse"];
  if (doc["frontLedStartPixel"].is<int>()) frontLedStartPixel = doc["frontLedStartPixel"].as<int>();
  if (ledHardware.type == FrontLedPolicy::Type::NeoPixel) frontLedStartPixel = min(int(frontLedStartPixel), ledHardware.ringCount());

  return true;
}
