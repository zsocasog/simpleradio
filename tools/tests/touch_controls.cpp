// Compile-time replay of FT6x36 contacts against the firmware's gesture recognizer.
#include <initializer_list>
#include "../../src/input/touch_panel.h"
#include "../../src/input/touch_gesture.h"
#include "../../src/display/footer_volume_motion.h"

using namespace TouchControls;
constexpr Target player{View::Player, Action::Reveal};
constexpr Target meter{View::Volume, Action::VolumeDrag};
constexpr Target volumeButton{View::Toolbar, target(View::Toolbar, 354, 282)};
constexpr Target station{View::Stations, Action::StationRow, 22, 7, 4};

constexpr bool volumeTakeover() {
  Gesture g;
  g.update(Contact::Released, player, 0, 0, 0);
  g.update(Contact::Single, player, 0, 100, 100);
  if (g.update(Contact::Released, player, 0, 0, 0).action != Action::None) return false;
  if (g.update(Contact::Released, player, 0, 0, 0, Gesture::DoubleTapMs).action != Action::Reveal) return false;
  g.update(Contact::Single, volumeButton, 0, 354, 282);
  if (g.update(Contact::Released, volumeButton, 0, 0, 0).action != Action::Volume) return false;
  // Touching the right edge at low volume must not send an absolute volume.
  if (g.update(Contact::Single, meter, 0, 400, 165).action != Action::None) return false;
  auto move = g.update(Contact::Single, meter, 0, 416, 165);
  if (move.action != Action::VolumeDrag || move.value != 4) return false;
  g.sentSteps += move.value;
  if (g.update(Contact::Single, meter, 0, 416, 165).action != Action::None) return false;
  // A concurrent encoder turn is retained: only the new finger movement is sent.
  if (g.update(Contact::Single, meter, 0, 408, 165).value != -2) return false;
  return g.update(Contact::Released, meter, 0, 0, 0).action == Action::None;
}

constexpr bool wakeAndCancel() {
  Gesture g;
  Target asleep{View::Standby, Action::Wake};
  g.update(Contact::Released, asleep, 0, 0, 0);
  if (g.update(Contact::Single, asleep, 0, 100, 100).action != Action::Wake) return false;
  g.update(Contact::Single, player, 0, 100, 100);
  if (g.update(Contact::Released, player, 0, 0, 0).action != Action::None) return false;
  g.update(Contact::Single, player, 0, 100, 100);
  g.update(Contact::Cancel, player, 0, 0, 0);
  if (g.update(Contact::Released, player, 0, 0, 0).action != Action::None) return false;
  g.update(Contact::Single, volumeButton, 0, 200, 190);
  Target remoteFeedback{View::VolumeFeedback, Action::Volume};
  return g.update(Contact::Released, remoteFeedback, 0, 0, 0).action == Action::None;
}

constexpr bool stationBrowsing() {
  Gesture g;
  g.update(Contact::Released, station, 0, 0, 0);
  if (g.update(Contact::Single, station, 1, 200, 200).action != Action::HoldList) return false;
  g.update(Contact::Single, station, 1, 200, 105);
  auto swipe = g.update(Contact::Released, station, 0, 0, 0);
  if (swipe.action != Action::Browse || swipe.value != 1 || swipe.pickerRequest != 7) return false;
  g.update(Contact::Single, station, 1, 200, 200);
  auto play = g.update(Contact::Released, station, 0, 0, 0);
  if (play.action != Action::StationRow || play.value != 22 || play.revision != 4) return false;
  g.update(Contact::Single, station, 1, 200, 200);
  Target afterEncoder = station;
  ++afterEncoder.request;
  if (g.update(Contact::Released, afterEncoder, 0, 0, 0).action != Action::None) return false;
  g.update(Contact::Single, station, 1, 200, 200);
  Target reordered = station;
  ++reordered.revision;
  return g.update(Contact::Released, reordered, 0, 0, 0).action == Action::None;
}

static_assert(volumeTakeover() && wakeAndCancel() && stationBrowsing());

constexpr bool playerTaps(Target surface, uint32_t t) {
  Gesture g;
  g.update(Contact::Released, surface, 0, 0, 0, t);
  g.update(Contact::Single, surface, 0, 90, 110, t + 10);
  if (g.update(Contact::Released, surface, 0, 0, 0, t + 70).action != Action::None) return false;
  if (g.update(Contact::Released, surface, 0, 0, 0, t + 155).action != Action::None) return false;
  g.update(Contact::Single, surface, 1, 96, 114, t + 180);
  if (g.update(Contact::Released, surface, 0, 0, 0, t + 245).action != Action::TogglePlay) return false;
  if (g.update(Contact::Released, surface, 0, 0, 0, t + 550).action != Action::None) return false;
  // Two distant taps must never toggle playback.
  g.update(Contact::Single, surface, 0, 80, 110, t + 600);
  g.update(Contact::Released, surface, 0, 0, 0, t + 650);
  g.update(Contact::Single, surface, 0, 200, 110, t + 715);
  if (g.update(Contact::Released, surface, 0, 0, 0, t + 780).action != Action::None) return false;
  if (g.update(Contact::Released, surface, 0, 0, 0, t + 1100).action != surface.action) return false;
  // A change of screen cancels the pending tap.
  g.update(Contact::Single, surface, 0, 75, 110, t + 1200);
  g.update(Contact::Released, surface, 0, 0, 0, t + 1250);
  g.update(Contact::Released, station, 0, 0, 0, t + 1320);
  return g.update(Contact::Released, surface, 0, 0, 0, t + 1800).action == Action::None;
}
static_assert(playerTaps(player, 0) && playerTaps(player, UINT32_MAX-140));
static_assert(playerTaps({View::Toolbar, Action::Dismiss}, 100));
static_assert(playerTaps({View::Toolbar, Action::None}, 100));
static_assert(playerTaps({View::InlineVolume, Action::None}, 100));

constexpr Action timedTaps(uint32_t interval, uint32_t gap) {
  Gesture g;
  const uint32_t t = UINT32_MAX - 100;
  g.update(Contact::Released, player, 0, 0, 0, t - 60, true, interval);
  g.update(Contact::Single, player, 1, 150, 100, t - 50, true, interval);
  g.update(Contact::Released, player, 0, 0, 0, t, true, interval);
  const auto next = g.update(Contact::Single, player, 1, 150, 110, t + gap, true, interval);
  if (next.action != Action::None) return next.action;
  return g.update(Contact::Released, player, 0, 0, 0, t + gap + 70, true, interval).action;
}
static_assert(timedTaps(160, 159) == Action::TogglePlay && timedTaps(160, 160) == Action::Reveal);
static_assert(timedTaps(500, 499) == Action::TogglePlay && timedTaps(500, 500) == Action::Reveal);

constexpr Action swipe(Target surface, int dx, int dy, int y = 110, uint32_t duration = 180, bool cancel = false) {
  Gesture g;
  g.update(Contact::Released, surface, 0, 0, 0, 1000);
  g.update(Contact::Single, surface, 0, 210, y, 1010);
  auto move = g.update(Contact::Single, surface, 0, 210 + dx, y + dy, 1070);
  if (move.action != Action::None) return move.action;
  if (cancel) g.update(Contact::Cancel, surface, 0, 0, 0, 1080);
  auto result = g.update(Contact::Released, surface, 0, 0, 0, 1010 + duration);
  if (g.update(Contact::Released, surface, 0, 0, 0, 1400 + duration).action != Action::None) return Action::Reveal;
  return result.action;
}
static_assert(swipe(player, -86, 12) == Action::Next && swipe(player, 60, -8) == Action::Previous);
static_assert(swipe({View::Toolbar, Action::Dismiss}, -94, 10) == Action::Next);
static_assert(swipe({View::InlineVolume, Action::None}, 120, 10) == Action::Previous);
static_assert(swipe(player, 30, 3) == Action::None && swipe(player, 90, 80) == Action::None);
static_assert(swipe(player, 72, 2, 110, 900) == Action::None);
static_assert(swipe(player, -110, 3, 110, 180, true) == Action::None);
static_assert(swipe(volumeButton, -120, 0, 280) == Action::None);
static_assert(swipe(station, 100, 4) == Action::None && swipe(meter, 100, 4) == Action::VolumeDrag);
static_assert(swipe({View::Settings, Action::ThemeChoices}, 150, 2) == Action::None);

constexpr bool uninterruptedButtons() {
  Gesture g;
  const Target button{View::Toolbar, Action::TogglePlay};
  g.update(Contact::Released, button, 0, 0, 0, 10);
  g.update(Contact::Single, button, 0, 112, 280, 20);
  if (g.update(Contact::Released, button, 0, 0, 0, 75).action != Action::TogglePlay) return false;
  g.update(Contact::Single, player, 0, 110, 150, 120, false);
  if (g.update(Contact::Released, player, 0, 0, 0, 160, false).action != Action::Reveal) return false;
  g.update(Contact::Single, player, 0, 110, 150, 220);
  g.update(Contact::Released, player, 0, 0, 0, 270);
  g.update(Contact::Single, player, 0, 110, 150, 350);
  if (g.update(Contact::Single, player, 0, 110, 103, 375).action != Action::PlayerVolume) return false;
  if (g.update(Contact::Released, player, 0, 0, 0, 395).action != Action::None) return false;
  return g.update(Contact::Released, player, 0, 0, 0, 900).action == Action::None;
}
static_assert(uninterruptedButtons());
constexpr bool directVolume(View view, Action tap) {
  const Target surface{view, tap};
  Gesture g;
  g.update(Contact::Released, surface, 1, 200, 190);
  g.update(Contact::Single, surface, 1, 200, 190);
  if (g.update(Contact::Single, surface, 1, 201, 183).action != Action::None) return false;
  auto up = g.update(Contact::Single, surface, 1, 201, 162);
  if (!g.playerVolume || up.action != Action::PlayerVolume || up.value != 4) return false;
  // An unaccepted delta stays pending. Acknowledging a sample makes it incremental.
  if (g.update(Contact::Single, surface, 1, 201, 162).value != 4) return false;
  g.sentSteps += up.value;
  if (g.update(Contact::Single, surface, 1, 201, 162).action != Action::None) return false;
  auto down = g.update(Contact::Single, surface, 1, 201, 210);
  if (down.action != Action::PlayerVolume || down.value != -6) return false;
  return g.update(Contact::Released, surface, 1, 0, 0).action == Action::None;
}
constexpr bool wrongDirection() {
  Gesture g;
  g.update(Contact::Released, player, 0, 0, 0);
  g.update(Contact::Single, player, 0, 100, 140);
  g.update(Contact::Single, player, 0, 127, 122);
  if (g.update(Contact::Single, player, 0, 128, 80).action != Action::None || g.playerVolume) return false;
  if (g.update(Contact::Released, player, 0, 0, 0).action != Action::None) return false;
  Target next{View::Toolbar, Action::Next};
  g.update(Contact::Single, next, 0, 200, 282);
  g.update(Contact::Single, next, 0, 200, 240);
  return !g.playerVolume && g.update(Contact::Released, next, 0, 0, 0).action == Action::None;
}
static_assert(directVolume(View::Player, Action::Reveal) && directVolume(View::Toolbar, Action::Dismiss));
static_assert(directVolume(View::Toolbar, Action::None) && wrongDirection());
static_assert(directVolume(View::InlineVolume, Action::None));
static_assert(footerVolumeValue.contains(466, 278) && !footerVolumeValue.contains(458, 19));
static_assert(target(View::InlineVolume, 200, 282) == Action::None);

constexpr bool footerVolumeReturn(uint32_t start) {
  using namespace FooterVolume;
  Motion motion;
  motion.touch(start);
  const uint32_t first = start + 450; // Artwork finishes after the finger is released.
  if (motion.frame(first) != 0 || motion.frame(first + TransitionMs) != 255) return false;
  const uint32_t halfReturn = first + HoldMs + TransitionMs / 2;
  const int halfway = motion.frame(halfReturn);
  if (halfway < 118 || halfway > 136) return false;
  motion.touch(halfReturn);
  if (motion.frame(halfReturn) != halfway || motion.frame(halfReturn + TransitionMs) != 255) return false;
  motion.touch(halfReturn + HoldMs);
  return motion.frame(halfReturn + 2 * HoldMs) == 255 &&
         motion.frame(halfReturn + 2 * HoldMs + TransitionMs) == 0 && !motion.active;
}
static_assert(footerVolumeReturn(1500) && footerVolumeReturn(UINT32_MAX - 700));
static_assert(FooterVolume::liveIndex(0, 24, true) == 11 && FooterVolume::liveIndex(11, 24, true) == 0);
static_assert(FooterVolume::liveIndex(12, 24, true) == 12 && FooterVolume::liveIndex(3, 24, false) == 3);
constexpr bool toolbarAndChoices() {
  for (const auto& b : toolbarButtons) {
    const int x = b.rect.x + b.rect.w / 2, y = b.rect.y + b.rect.h / 2;
    if (target(View::Player, x, y) != Action::Reveal || target(View::Toolbar, x, y) != b.action) return false;
  }
  for (int i = 0; i < 6; ++i) {
    const auto r = themeRect(i);
    if (choiceAt(View::ThemeChoices, r.x + r.w / 2, r.y + r.h / 2) != i ||
        target(View::ThemeChoices, r.x, r.y) != Action::SelectChoice) return false;
  }
  const auto page = View::FooterChoices;
  int found = 0;
  for (int group = 0; group < 3; ++group) {
    const auto category = footerGroupRect(group);
    if (target(page, category.x, category.y) != Action::FooterGroup || footerGroupAt(category.x,category.y) != group) return false;
    for (int row = 0; row < 3; ++row) {
      const auto r = footerOptionRect(row);
      const int i = choiceAt(page, r.x + r.w / 2, r.y + r.h / 2, group);
      if (group == 2 && row == 2) {
        if (i != -1 || target(page, r.x, r.y, group) != Action::None) return false;
        continue;
      }
      if (i < 0 || footerGroupFor(i) != group || target(page, r.x, r.y, group) != Action::SelectChoice) return false;
      if (group == 1 && i != 2 + row) return false;
      found |= 1 << i;
    }
    if (choiceAt(page, 85, 270, group) != 8 || target(page, 85, 270, group) != Action::SelectChoice) return false;
  }
  if (found != 255 || target(page, 35, 29) != Action::Back || target(page, 198, 100) != Action::None) return false;
  Gesture g;
  Target choice{View::FooterChoices, Action::SelectChoice, 3, 0, 5};
  g.update(Contact::Released, choice, 0, 0, 0);
  g.update(Contact::Single, choice, 1, 350, 130);
  auto newer = choice;
  newer.revision++;
  return g.update(Contact::Released, newer, 0, 0, 0).action == Action::None;
}
static_assert(toolbarAndChoices());
static_assert(target(View::Toolbar, 80, 120) == Action::Dismiss);
static_assert(target(View::Settings, 70, 135) == Action::ThemeChoices);
static_assert(target(View::Settings, 70, 180) == Action::Brightness);
static_assert(target(View::Settings, 70, 240) == Action::ToggleInvert);
static_assert(target(View::Settings, 70, 280) == Action::ToggleLed);
static_assert(brightnessRowAt(240, 180, false) == -1 && brightnessRowAt(240, 180, true) == 1);
static_assert(brightnessRowAt(240, 274, false) == -1 && brightnessRowAt(240, 274, true) == 2);
static_assert(brightnessRowAt(240, 226, false) == 0 && brightnessRowAt(240, 226, true) == -1);
static_assert(brightnessValue(0) == 13 && brightnessValue(479) == 255);
static_assert(brightnessModeAt(100, 92) == 0 && brightnessModeAt(340, 92) == 1);
static_assert(target(View::Brightness, 240, 226) == Action::BrightnessDrag);
static_assert(target(View::Brightness, 30, 30) == Action::Back);
constexpr bool brightnessGestures() {
  for (int v = brightnessMin; v <= 255; ++v) if (brightnessValue(brightnessThumb(v)) != v) return false;
  Gesture g;
  Target day{View::Brightness, Action::BrightnessDrag, 1, 0, 2};
  Target night{View::Brightness, Action::BrightnessDrag, 2, 0, 2};
  g.update(Contact::Released, day, 0, 0, 0);
  g.update(Contact::Single, day, 1, 80, 180);
  if (g.update(Contact::Single, day, 1, 450, 180).action != Action::None) return false;
  const auto saved = g.update(Contact::Released, day, 0, 0, 0);
  if (saved.action != Action::BrightnessDrag || saved.value != 255) return false;
  g.update(Contact::Single, day, 1, 140, 180);
  g.update(Contact::Single, night, 1, 148, 264);
  if (g.update(Contact::Released, night, 0, 0, 0).action != Action::None) return false;
  g.update(Contact::Single, night, 1, 140, 274);
  g.update(Contact::Cancel, night, 0, 0, 0);
  if (g.update(Contact::Released, night, 0, 0, 0).action != Action::None) return false;
  g.update(Contact::Single, night, 1, 140, 274);
  ++night.revision;
  return g.update(Contact::Released, night, 0, 0, 0).action == Action::None;
}
static_assert(brightnessGestures());
static_assert(target(View::VolumeFeedback, 20, 20) == Action::Volume);
static_assert(target(View::Volume, 20, 240) == Action::Quieter);
static_assert(target(View::Volume, 480, 240) == Action::None);
constexpr uint8_t origin[] = {1, 0, 0, 0, 0};
constexpr uint8_t opposite[] = {1, 0x81, 0x3f, 0x21, 0xdf}; // (319,479), finger 2
constexpr uint8_t multi[] = {2, 0, 0, 0, 0};
constexpr uint8_t statusWithFlags[] = {0x81, 0, 12, 0, 24};
constexpr uint8_t releasedWithFlags[] = {0x80, 0, 0, 0, 0};
constexpr auto a = TouchPanel::decode(origin, 1, false, 480, 320);
constexpr auto b = TouchPanel::decode(opposite, 1, false, 480, 320);
static_assert(a.x == 0 && a.y == 319 && b.x == 479 && b.y == 0 && b.id == 2);
constexpr auto flippedA = TouchPanel::decode(origin, 3, false, 480, 320);
constexpr auto flippedB = TouchPanel::decode(opposite, 3, false, 480, 320);
static_assert(flippedA.x == 479 && flippedA.y == 0 && flippedB.x == 0 && flippedB.y == 319);
static_assert(flippedB.id == b.id);
static_assert(TouchPanel::decode(origin, 3, true, 480, 320).x == 0);
static_assert(TouchPanel::decode(multi, 1, false, 480, 320).contact == Contact::Cancel);
static_assert(TouchPanel::decode(statusWithFlags, 1, false, 480, 320).contact == Contact::Single);
static_assert(TouchPanel::decode(releasedWithFlags, 1, false, 480, 320).contact == Contact::Released);
