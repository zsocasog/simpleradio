#pragma once

#include "../config/hardware_config.h"
#if HAS_TOUCH
#include "../i18n/i18n.h"

namespace TouchSettings {
using Label = const char* I18n::Language::*;
struct FooterChoice { const char* mode; const char* style; Label label; };
constexpr FooterChoice footers[] = {
  {"spectrum", nullptr, &I18n::Language::TOUCH_SPECTRUM}, {"controls", nullptr, &I18n::Language::TOUCH_CONTROLS},
  {"vu", "bars", &I18n::Language::TOUCH_VU_BARS}, {"vu", "symmetric", &I18n::Language::TOUCH_VU_SYMMETRIC},
  {"vu", "classic", &I18n::Language::TOUCH_VU_CLASSIC}, {"volume", nullptr, &I18n::Language::VOLUME_TITLE},
  {"datetime", nullptr, &I18n::Language::TOUCH_CLOCK}, {"station", nullptr, &I18n::Language::TOUCH_STATION},
  {"off", nullptr, &I18n::Language::TOUCH_OFF}
};
struct ThemeChoice { const char* key; Label label; };
constexpr ThemeChoice themes[] = {
  {"amber", &I18n::Language::TOUCH_AMBER}, {"green", &I18n::Language::TOUCH_GREEN},
  {"blue", &I18n::Language::TOUCH_BLUE}, {"cyan", &I18n::Language::TOUCH_CYAN},
  {"red", &I18n::Language::TOUCH_RED}, {"custom", &I18n::Language::TOUCH_CUSTOM}
};
enum class Field { Footer, Theme, Led, Invert, AutoBrightness, Brightness, DayBrightness, NightBrightness };
enum class Save { Idle, Pending, Saved, Failed };
int selectedFooter();
int selectedTheme();
bool ledAvailable();
void acknowledgeGuide();
bool submit(Field field, int choice);
Save takeResult();
bool service(bool writable);
}
#endif
