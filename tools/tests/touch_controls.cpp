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
  if (g.update(Contact::Released, player, 0, 0, 0).action != Action::Reveal) return false;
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
  for (auto page : {View::FooterChoices, View::ThemeChoices}) {
    for (int i = 0; i < (page == View::FooterChoices ? 9 : 6); ++i) {
      const auto r = choiceRect(page, i);
      if (choiceAt(page, r.x + r.w / 2, r.y + r.h / 2) != i || target(page, r.x, r.y) != Action::SelectChoice) return false;
    }
    if (target(page, 35, 29) != Action::Back || target(page, 240, 100) != Action::None) return false;
  }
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
static_assert(target(View::Settings, 70, 180) == Action::ThemeChoices);
static_assert(target(View::Settings, 70, 260) == Action::ToggleLed);
static_assert(target(View::VolumeFeedback, 20, 20) == Action::Volume);
static_assert(target(View::Volume, 20, 240) == Action::Quieter);
static_assert(target(View::Volume, 480, 240) == Action::None);
constexpr uint8_t origin[] = {1, 0, 0, 0, 0};
constexpr uint8_t opposite[] = {1, 0x81, 0x3f, 0x21, 0xdf}; // (319,479), finger 2
constexpr uint8_t multi[] = {2, 0, 0, 0, 0};
constexpr auto a = TouchPanel::decode(origin, 1, false, 480, 320);
constexpr auto b = TouchPanel::decode(opposite, 1, false, 480, 320);
static_assert(a.x == 0 && a.y == 319 && b.x == 479 && b.y == 0 && b.id == 2);
static_assert(TouchPanel::decode(origin, 3, true, 480, 320).x == 0);
static_assert(TouchPanel::decode(multi, 1, false, 480, 320).contact == Contact::Cancel);
