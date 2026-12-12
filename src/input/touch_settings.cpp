#include "touch_settings.h"
#if HAS_TOUCH
#include "touch_controls.h"
#include "../config/app_config.h"
#include "../led/status_led.h"
#include <atomic>
#include <iterator>

namespace TouchSettings {
// The display owns submission and acknowledgement. The main loop is the only
// consumer and serializes the file write with WebUI settings and LED updates.
static std::atomic<Save> state{Save::Idle};
static Field pendingField;
static int pendingChoice;
static std::atomic<bool> guideAcknowledged{false};

void acknowledgeGuide() { guideAcknowledged.store(true); }

int selectedFooter() {
  const auto& c = AppConfig::instance();
  for (size_t i = 0; i < std::size(footers); ++i) {
    const auto& choice = footers[i];
    if (c.displayFooterMode == choice.mode && (!choice.style || c.displayVuStyle == choice.style)) return i;
  }
  return -1;
}

int selectedTheme() {
  const auto& c = AppConfig::instance();
  for (size_t i = 0; i < std::size(themes); ++i) if (c.themeAccent == themes[i].key) return i;
  return -1;
}

bool ledAvailable() {
  const auto& led = StatusLed::instance();
  return led.ready() && led.hardware().type != FrontLedPolicy::Type::None;
}

bool submit(Field field, int choice) {
  if (state.load() != Save::Idle || choice < 0) return false;
  const bool level = field == Field::Brightness || field == Field::DayBrightness || field == Field::NightBrightness;
  const int count = field == Field::Footer ? std::size(footers) : field == Field::Theme ? std::size(themes) : level ? 256 : 2;
  if (choice >= count || (level && choice < TouchControls::brightnessMin)) return false;
  pendingField = field;
  pendingChoice = choice;
  state.store(Save::Pending);
  return true;
}

Save takeResult() {
  const Save result = state.load();
  if (result == Save::Saved || result == Save::Failed) state.store(Save::Idle);
  return result;
}

bool service(bool writable) {
  static uint32_t lastGuideAttempt = 0;
  auto& config = AppConfig::instance();
  if (guideAcknowledged.load() && writable) {
    if (config.touchGuideSeen) guideAcknowledged.store(false);
    else if (!lastGuideAttempt || millis() - lastGuideAttempt >= 5000) {
      lastGuideAttempt = millis();
      config.touchGuideSeen = true;
      if (config.save()) guideAcknowledged.store(false);
      else config.touchGuideSeen = false;
    }
  }
  if (state.load() != Save::Pending) return false;
  JsonDocument change, previous;
  bool changed = false;
  switch (pendingField) {
    case Field::Footer: {
      const auto& choice = footers[pendingChoice];
      changed = selectedFooter() != pendingChoice;
      previous["displayFooterMode"] = config.displayFooterMode;
      change["displayFooterMode"] = choice.mode;
      if (choice.style) {
        previous["displayVuStyle"] = config.displayVuStyle;
        change["displayVuStyle"] = choice.style;
      }
      break;
    }
    case Field::Theme:
      changed = selectedTheme() != pendingChoice;
      previous["themeAccent"] = config.themeAccent;
      change["themeAccent"] = themes[pendingChoice].key;
      break;
    case Field::Led:
      writable &= ledAvailable();
      changed = config.frontLedEnabled != bool(pendingChoice);
      previous["frontLedEnabled"] = config.frontLedEnabled;
      change["frontLedEnabled"] = bool(pendingChoice);
      break;
    case Field::Invert:
      changed = config.displayInvert != bool(pendingChoice);
      previous["displayInvert"] = config.displayInvert;
      change["displayInvert"] = bool(pendingChoice);
      break;
    case Field::AutoBrightness:
      changed = config.autoBrightness != bool(pendingChoice);
      previous["autoBrightness"] = config.autoBrightness;
      change["autoBrightness"] = bool(pendingChoice);
      break;
    case Field::Brightness:
      changed = config.brightness != pendingChoice;
      previous["brightness"] = config.brightness;
      change["brightness"] = pendingChoice;
      break;
    case Field::DayBrightness:
      changed = config.dayBrightness != pendingChoice;
      previous["dayBrightness"] = config.dayBrightness;
      change["dayBrightness"] = pendingChoice;
      break;
    case Field::NightBrightness:
      changed = config.nightBrightness != pendingChoice;
      previous["nightBrightness"] = config.nightBrightness;
      change["nightBrightness"] = pendingChoice;
      break;
  }
  bool saved = writable && !previous.overflowed() && !change.overflowed();
  if (saved && changed) {
    saved = config.applyJson(change) && config.save();
    if (!saved) config.applyJson(previous);
    else StatusLed::instance().applyConfig();
  }
  state.store(saved ? Save::Saved : Save::Failed);
  return saved && changed;
}
}
#endif
