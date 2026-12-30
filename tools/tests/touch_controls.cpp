// Compile-time replay of FT6x36 contacts against the firmware's gesture recognizer.
#include <initializer_list>
#include "../../src/input/touch_panel.h"
#include "../../src/input/touch_gesture.h"
#include "../../src/input/touch_eq.h"
#include "../../src/display/footer_volume_motion.h"

using namespace TouchControls;
constexpr Target player{View::Player, Action::Reveal};
constexpr Target meter{View::InlineVolume, target(View::InlineVolume, 400, 280)};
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
  if (g.update(Contact::Single, meter, 0, 400, 280).action != Action::None) return false;
  auto move = g.update(Contact::Single, meter, 0, 416, 280);
  if (move.action != Action::VolumeDrag || move.value != 4) return false;
  g.sentSteps += move.value;
  if (g.update(Contact::Single, meter, 0, 416, 280).action != Action::None) return false;
  // A concurrent encoder turn is retained: only the new finger movement is sent.
  if (g.update(Contact::Single, meter, 0, 408, 280).value != -2) return false;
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
  Target remoteFeedback{View::InlineVolume, Action::Mute};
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
static_assert(swipe(volumeButton, -120, 0, 280) == Action::CycleFooter);
static_assert(swipe(player,-120,-50,260) == Action::CycleFooter);
static_assert(swipe(player,80,30,239) == Action::Previous);
static_assert(swipe(player,80,30,240) == Action::CycleFooter);
static_assert(swipe(player,42,3,300,860) == Action::CycleFooter);
static_assert(swipe(player,30,1,277) == Action::None);
static_assert(swipe(player,-100,4,270,120,true) == Action::None);
static_assert(swipe(player,1,45,270) == Action::PlayerVolume);
static_assert(swipe({View::InlineVolume, Action::None},-80,10,295) == Action::CycleFooter);
static_assert(swipe({View::Toolbar,Action::Previous},120,-15,270) == Action::CycleFooter);
static_assert(swipe({View::Toolbar,Action::Next},-95,8,270) == Action::CycleFooter);
static_assert(swipe(meter,-120,0,280) == Action::VolumeDrag);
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
// A single last report just across a step must not adjust volume. A
// second live sample confirms a deliberate fine adjustment, in either
// direction, without sending the same increment twice.
constexpr bool volumeReleaseNoise(Target surface, bool vertical, int direction, int jitter, bool confirm) {
  Gesture g;
  const int at = vertical ? 31 : 19;
  const Action action = vertical ? Action::PlayerVolume : Action::VolumeDrag;
  auto move = [&](int pixels, uint32_t now) {
    return g.update(Contact::Single, surface, 1, 200 + (vertical ? 0 : direction * pixels),
                    160 - (vertical ? direction * pixels : 0), now);
  };
  g.update(Contact::Released, surface, 0, 0, 0, 0);
  move(0, 10);
  auto first = move(at, 52);
  if (first.action != action || first.value != 4 * direction) return false;
  g.sentSteps += first.value;
  if (move(at, 72).action != Action::None || move(at + jitter, 84).action != Action::None) return false;
  if (confirm) {
    const auto step = move(at + jitter, 96);
    if (step.action != action || step.value != direction * ((3 + jitter) / 4)) return false;
    g.sentSteps += step.value;
    if (move(at + jitter, 108).action != Action::None || move(at, 120).action != Action::None) return false;
  }
  if (g.update(Contact::Released, surface, 0, 0, 0, 132).action != Action::None) return false;
  // Neither lift-off nor the start of the next touch can flush the tail.
  return move(0, 155).action == Action::None && !g.confirmedX && !g.confirmedY && !g.sentSteps;
}

constexpr bool navigationReleaseNoise(Target surface, int y, int threshold, Action expected, int sign, bool confirm) {
  Gesture g;
  const bool list = surface.view == View::Stations;
  auto sample = [&](Contact c, int distance, uint32_t now) {
    return g.poll(c, surface, 1, 200 + (list ? 0 : distance * sign),
                  y + (list ? distance * sign : 0), now, true, 240, {});
  };
  sample(Contact::Released, 0, 0);
  sample(Contact::Single, 0, 10);
  sample(Contact::Single, threshold-1, 75);
  sample(Contact::Single, threshold-1, 105);
  sample(Contact::Single, threshold, 117);
  if (confirm) sample(Contact::Single, threshold, 129);
  const auto first = sample(Contact::Released, 0, 143);
  const auto second = sample(Contact::Released, 0, 179);
  const bool delayed = g.start.view == View::Player && threshold == Gesture::SwipeDistance;
  if ((delayed ? first : second).action != Action::None) return false;
  const auto result = delayed ? second : first;
  if (result.action != (confirm ? expected : Action::None)) return false;
  if (confirm && (list || expected == Action::CycleFooter) && result.value != -sign) return false;
  return sample(Contact::Released, 0, 235).action == Action::None;
}

constexpr bool liftOff() {
  for (int sign : {-1, 1}) for (bool confirm : {false, true}) {
    for (int jitter = 1; jitter <= 7; ++jitter) {
      if (!volumeReleaseNoise(player, true, sign, jitter, confirm) ||
          !volumeReleaseNoise(meter, false, sign, jitter, confirm)) return false;
    }
    if (!navigationReleaseNoise(player, 150, 56, sign < 0 ? Action::Next : Action::Previous, sign, confirm) ||
        !navigationReleaseNoise(player, 280, 38, Action::CycleFooter, sign, confirm) ||
        !navigationReleaseNoise(station, 160, 30, Action::Browse, sign, confirm)) return false;
    const Target row{View::Brightness, Action::BrightnessDrag, 0};
    Gesture g;
    g.update(Contact::Released, row, 0, 0, 0, 0);
    g.update(Contact::Single, row, 1, 120, 226, 10);
    g.update(Contact::Single, row, 1, 210, 226, 70);
    g.update(Contact::Single, row, 1, 210 + sign*5, 226, 82);
    if (confirm) g.update(Contact::Single, row, 1, 210 + sign*5, 226, 94);
    const int preview = brightnessValue(g.startX + g.confirmedX);
    const auto end = g.update(Contact::Released, row, 0, 0, 0, 106);
    if (end.action != Action::BrightnessDrag || end.value != preview ||
        end.value != brightnessValue(210 + (confirm ? sign*5 : 0))) return false;
  }
  return true;
}
static_assert(liftOff());
static_assert(target(View::InlineVolume, 200, 282) == Action::VolumeDrag);
static_assert(target(View::InlineVolume, 264, 196) == Action::Quieter);
static_assert(target(View::InlineVolume, 336, 196) == Action::Mute);
static_assert(target(View::InlineVolume, 408, 196) == Action::Louder);
static_assert(target(View::InlineVolume, 336, 112) == Action::Dismiss);

constexpr bool volumeStepsAndRelease(uint32_t now) {
  constexpr Target plus{View::InlineVolume, Action::Louder};
  constexpr Target mute{View::InlineVolume, Action::Mute};
  Gesture g;
  auto sample = [&](Contact c, Target t, int x, int y, uint32_t dt) {
    return g.update(c,t,0,x,y,now+dt).action;
  };
  sample(Contact::Released,plus,0,0,0);
  sample(Contact::Single,plus,408,196,10);
  if (sample(Contact::Released,plus,408,196,80) != Action::Louder) return false;
  sample(Contact::Single,plus,408,196,100);
  if (sample(Contact::Single,plus,408,196,529) != Action::None ||
      sample(Contact::Single,plus,408,196,530) != Action::Louder ||
      sample(Contact::Single,plus,408,196,600) != Action::None ||
      sample(Contact::Single,plus,408,196,635) != Action::Louder ||
      sample(Contact::Released,plus,408,196,640) != Action::None) return false;
  sample(Contact::Single,plus,408,196,710);
  if (sample(Contact::Single,mute,336,196,740) != Action::None ||
      sample(Contact::Released,mute,336,196,760) != Action::None) return false;
  sample(Contact::Single,mute,336,196,800);
  if (sample(Contact::Single,mute,336,196,1400) != Action::None ||
      sample(Contact::Released,mute,336,196,1410) != Action::Mute) return false;
  // A metadata swipe ending on the newly visible mute button stays a swipe.
  constexpr Target info{View::InlineVolume, Action::Dismiss};
  sample(Contact::Single,info,336,90,1500);
  return sample(Contact::Single,mute,336,196,1600) == Action::PlayerVolume &&
         sample(Contact::Released,mute,336,196,1650) == Action::None;
}
static_assert(volumeStepsAndRelease(1000) && volumeStepsAndRelease(UINT32_MAX-400));

constexpr bool unifiedVolumeTiming(uint32_t now) {
  using namespace FooterVolume;
  for (auto hold : {2000u, 3000u, 5000u}) {
    Feedback f;
    f.show(now, 45, hold != 2000, hold == 5000);
    if (f.frame(now + 600) != 0 || f.frame(now + 800) != 255) return false;
    f.show(now + 900, 50, hold != 2000);
    if (f.frame(now + 900 + hold) != 255 ||
        f.frame(now + 900 + hold + 90) < 120 || f.frame(now + 900 + hold + 180) || f.active || f.fromToolbar) return false;
  }
  Glint g;
  g.update(now, 35, 40, false);
  if (g.highlight(now,128,2048) < 100 || g.highlight(now,1920,2048)) return false;
  g.update(now+50,40,38,true);
  if (!g.highlight(now+900,1920,2048) || g.highlight(now+900,128,2048)) return false;
  g.update(now+980,38,38,false);
  if (!g.falling || !g.highlight(now+980,1920,2048) || g.highlight(now+1500,128,2048)) return false;
  g.update(now+1700,38,0,false);
  if (g.visibleUnits(now+1800,0,24) <= 0 || g.visibleUnits(now+2000,0,24) != 0) return false;
  g.update(now+2100,0,38,false);
  return g.visibleUnits(now+2100,2048,24) == 0 && g.visibleUnits(now+2360,2048,24) == 2048;
}
static_assert(unifiedVolumeTiming(0) && unifiedVolumeTiming(UINT32_MAX - 100));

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
static_assert(sizeof(TouchPanel::Frame) == 11);
constexpr TouchPanel::Frame origin = {1, 0, 0, 0, 0};
constexpr TouchPanel::Frame opposite = {1, 0x81, 0x3f, 0x21, 0xdf}; // (319,479), finger 2
constexpr TouchPanel::Frame multi = {2, 0, 0, 0, 0};
constexpr TouchPanel::Frame statusWithFlags = {0x81, 0, 12, 0, 24};
constexpr TouchPanel::Frame releasedWithFlags = {0x80, 0, 0, 0, 0};
constexpr auto a = TouchPanel::decode(origin, 1, false, 480, 320);
constexpr auto b = TouchPanel::decode(opposite, 1, false, 480, 320);
static_assert(a.x == 0 && a.y == 319 && b.x == 479 && b.y == 0 && b.id == 2);
constexpr auto flippedA = TouchPanel::decode(origin, 3, false, 480, 320);
constexpr auto flippedB = TouchPanel::decode(opposite, 3, false, 480, 320);
static_assert(flippedA.x == 479 && flippedA.y == 0 && flippedB.x == 0 && flippedB.y == 319);
static_assert(flippedB.id == b.id);
static_assert(TouchPanel::decode(origin, 3, true, 480, 320).x == 0);
static_assert(TouchPanel::decode(multi, 1, false, 480, 320).contact == Contact::Unstable);
static_assert(TouchPanel::decode(statusWithFlags, 1, false, 480, 320).contact == Contact::Single);
static_assert(TouchPanel::decode(releasedWithFlags, 1, false, 480, 320).contact == Contact::Released);

constexpr uint8_t two[] = {2,0x80,40,0x20,80,54,10,0x80,90,0x10,120};
constexpr uint8_t swapped[] = {2,0x80,90,0x10,120,54,10,0x80,40,0x20,80};
constexpr uint8_t duplicate[] = {2,0,40,0x20,80,54,10,0,90,0x20,120};
constexpr uint8_t invalid[] = {2,0,40,0x20,80,54,10,0,90,0x1f,120};
constexpr auto pairA = TouchPanel::decode(two, 3, false, 480, 320);
constexpr auto pairB = TouchPanel::decode(swapped, 3, false, 480, 320);
static_assert(pairA.contact == Contact::Pair && pairA.x == 359 && pairA.y == 90 && pairA.id == 1);
static_assert(pairA.second.x == 399 && pairA.second.y == 40 && pairA.second.id == 2);
static_assert(pairB.x == pairA.x && pairB.second.x == pairA.second.x);
static_assert(TouchPanel::decode(duplicate, 3, false, 480, 320).contact == Contact::Unstable);
static_assert(TouchPanel::decode(invalid, 3, false, 480, 320).contact == Contact::Unstable);
constexpr TouchPanel::Frame three = {3};
static_assert(TouchPanel::decode(three, 3, false, 480, 320).contact == Contact::Cancel);
constexpr TouchPanel::Frame lifting = {1,0x40,90,0x10,120,0,0,0x80,40,0x20,80};
static_assert(TouchPanel::decode(lifting,3,false,480,320).id == 2);
constexpr TouchPanel::Frame lifted = {2,0x40,90,0x10,120,0,0,0x80,40,0x20,80};
static_assert(TouchPanel::decode(lifted,3,false,480,320).contact == Contact::Unstable);
static_assert(TouchPanel::decode(swapped, 1, true, 480, 320).second.y == 279);

constexpr Command paired(Gesture& g, Target screen, int x, int y, uint32_t now, int delta = 0, bool allow = true) {
  return g.update(Contact::Pair,screen,1,x,y,now,allow,240,{x+80+delta,y+6,2});
}
constexpr Command pairStroke(Target screen, int dx, int dy, uint32_t age=230, int join=30, int lift=20) {
  Gesture g;
  const uint32_t t=UINT32_MAX-55;
  g.update(Contact::Released,screen,0,0,0,t-10);
  g.update(Contact::Single,screen,2,250,146,t);
  paired(g,screen,170,140,t+join);
  const auto move=paired(g,screen,170+dx,140+dy,t+join+30);
  if (move.action != Action::None && move.action != Action::PreviewBrightness) return move;
  g.update(Contact::Single,screen,1,170+dx,140+dy,t+age-lift);
  return g.update(Contact::Released,screen,0,0,0,t+age);
}
static_assert(pairStroke(player,1,2).action == Action::PlayerMute);
static_assert(pairStroke(player,0,0,380).action == Action::None);
static_assert(pairStroke(player,0,0,260,101).action == Action::PlayerMute);
static_assert(pairStroke(player,0,0,280,30,150).action == Action::PlayerMute);
static_assert(pairStroke(player,0,0,310,210).action == Action::None);
static_assert(pairStroke(player,0,0,340,30,230).action == Action::None);
static_assert(pairStroke(player,-120,4).action == Action::CycleFooter && pairStroke(player,-120,4).value == 1);
static_assert(pairStroke(player,120,4).value == -1 && pairStroke(player,120,4,1200).action == Action::None);
static_assert(pairStroke(player,-40,9,800).action == Action::CycleFooter);
static_assert(pairStroke(player,-32,7).action == Action::None);
static_assert(pairStroke(player,80,80).action == Action::None);
static_assert(pairStroke(player,2,-80).action == Action::CommitBrightness && pairStroke(player,2,-80).value == -80);
static_assert(pairStroke(player,2,80,2100).action == Action::CommitBrightness);
static_assert(pairStroke({View::Toolbar,Action::Dismiss},0,0).action == Action::PlayerMute);
static_assert(pairStroke({View::InlineVolume,Action::Volume},0,0).action == Action::PlayerMute);
static_assert(pairStroke(station,0,0).action == Action::None && pairStroke(meter,0,0).action == Action::PlayerMute);
static_assert(pairStroke({View::Settings,Action::ToggleLed},0,0).action == Action::None);
static_assert(dragBrightness(230,-130)==255 && dragBrightness(55,75)==brightnessMin && dragBrightness(150,0)==150);

constexpr bool pairSafety() {
  int view=0, seen=0;
  for(int i=0;i<9;++i) {
    seen |= 1<<view;
    const int next=cycleFooter(view,1);
    if(cycleFooter(next,-1)!=view) return false;
    view=next;
  }
  if(view || seen!=511) return false;
  Gesture g;
  g.update(Contact::Released,player,0,0,0,0);
  g.update(Contact::Single,player,1,90,180,10);
  if(g.update(Contact::Single,player,1,90,150,30).action!=Action::PlayerVolume) return false;
  paired(g,player,90,150,50);
  if(g.update(Contact::Released,player,0,0,0,100).action!=Action::None) return false;
  paired(g,player,100,150,200);
  if(paired(g,player,101,110,260).action!=Action::PreviewBrightness) return false;
  g.update(Contact::Cancel,player,0,0,0,290);
  if(g.update(Contact::Released,player,0,0,0,340).action!=Action::None) return false;
  paired(g,player,100,140,400);
  paired(g,player,80,140,470,40); // pinch
  if(g.update(Contact::Released,player,0,0,0,510).action!=Action::None) return false;
  paired(g,player,180,160,590);
  Target changed=player; changed.revision=90;
  if(g.update(Contact::Released,changed,0,0,0,640).action!=Action::None) return false;
  paired(g,player,100,150,710,0,false);
  if(g.update(Contact::Released,player,0,0,0,790).action!=Action::None) return false;
  paired(g,{View::Toolbar,Action::Dismiss},100,245,900);
  if(g.update(Contact::Released,{View::Toolbar,Action::Dismiss},0,0,0,960).action!=Action::None) return false;
  paired(g,player,100,260,970);
  if(g.update(Contact::Released,player,0,0,0,990).action!=Action::PlayerMute) return false;
  if(paired(g,{View::Standby,Action::Wake},100,150,1000).action!=Action::Wake) return false;
  if(g.update(Contact::Released,player,0,0,0,1060).action!=Action::None) return false;
  paired(g,player,100,150,1090);
  if(g.update(Contact::Released,player,0,0,0,1150).action!=Action::PlayerMute) return false;
  return g.update(Contact::Released,player,0,0,0,1460).action==Action::None;
}
static_assert(pairSafety());

// Replay complete rotated register reports through both the panel decoder
// and the recognizer. The controller may swap slots while tracking two IDs.
constexpr Command fromPanel(Gesture& g, const TouchPanel::Frame& report, uint32_t at) {
  const auto s=TouchPanel::decode(report,3,false,480,320);
  return g.update(s.contact,player,s.id,s.x,s.y,at,true,240,s.second);
}
constexpr bool panelGestures() {
  constexpr TouchPanel::Frame up{};
  constexpr TouchPanel::Frame left[] = {
    {2,0x80,90,0x10,220,0,0,0x80,40,0x20,180},
    {2,0x80,40,0x21,24,0,0,0x80,90,0x11,64}
  };
  constexpr TouchPanel::Frame higher = {2,0x80,55,0x10,120,0,0,0x80,5,0x20,80};
  Gesture g;
  fromPanel(g,up,0);fromPanel(g,two,60);fromPanel(g,swapped,80);
  if(fromPanel(g,up,150).action!=Action::PlayerMute) return false;
  fromPanel(g,left[0],320);fromPanel(g,left[1],390);
  const auto view=fromPanel(g,up,480);
  if(view.action!=Action::CycleFooter || view.value!=1) return false;
  fromPanel(g,two,700);
  const auto preview=fromPanel(g,higher,775);
  if(preview.action!=Action::PreviewBrightness || preview.value!=-35) return false;
  if(fromPanel(g,up,900).action!=Action::CommitBrightness) return false;
  fromPanel(g,two,1100);fromPanel(g,invalid,1200);fromPanel(g,invalid,1310);
  return fromPanel(g,up,1320).action==Action::None;
}
static_assert(panelGestures());

constexpr bool intermittentContacts() {
  constexpr TouchPanel::Frame up{};
  constexpr TouchPanel::Frame initial = {1,0x80,80,0x00,110};
  // Two reports with the same physical contacts but reassigned IDs.
  constexpr TouchPanel::Frame reassigned = {2,0x80,45,0x00,80,0,0,0x80,93,0x10,120};
  constexpr TouchPanel::Frame upDrag = {2,0x80,6,0x00,80,0,0,0x80,54,0x10,120};
  constexpr TouchPanel::Frame leftDrag = {2,0x80,44,0x00,148,0,0,0x80,92,0x10,189};
  Gesture g;
  fromPanel(g,up,0);
  fromPanel(g,initial,100);fromPanel(g,two,218);
  fromPanel(g,reassigned,250);fromPanel(g,lifted,290);fromPanel(g,lifting,325);
  if(fromPanel(g,up,369).action!=Action::PlayerMute || !g.pairResult) return false;
  if(fromPanel(g,up,395).action!=Action::None || g.pairResult) return false;
  fromPanel(g,duplicate,500);fromPanel(g,two,530);fromPanel(g,lifting,565);
  if(fromPanel(g,upDrag,604).action!=Action::PreviewBrightness) return false;
  fromPanel(g,invalid,640);fromPanel(g,lifting,677);
  if(fromPanel(g,up,757).action!=Action::CommitBrightness) return false;
  fromPanel(g,two,880);fromPanel(g,lifting,910);fromPanel(g,leftDrag,946);
  fromPanel(g,invalid,984);
  if(fromPanel(g,up,1020).action!=Action::CycleFooter) return false;
  // A partial contact by itself or a third finger must never issue a command.
  fromPanel(g,duplicate,1100);fromPanel(g,initial,1130);
  if(fromPanel(g,up,1145).action!=Action::None || g.pendingTap) return false;
  fromPanel(g,two,1200);fromPanel(g,three,1250);fromPanel(g,two,1280);
  if(fromPanel(g,up,1310).action!=Action::None || !g.pairResult) return false;
  // A true single-finger swipe remains captured even when a pair arrives.
  g.update(Contact::Single,player,1,100,140,1400);
  g.update(Contact::Single,player,1,123,140,1440);
  paired(g,player,127,140,1460);
  if(fromPanel(g,up,1510).action!=Action::None) return false;
  return fromPanel(g,up,1900).action==Action::None;
}
static_assert(intermittentContacts());

constexpr bool horizontalHandover() {
  Gesture g;
  auto poll = [&](Contact contact,int x,uint32_t now) {
    return g.poll(contact,player,1,x,150,now,true,240,{x+60,157,2});
  };
  poll(Contact::Released,0,0);
  poll(Contact::Single,310,10);
  poll(Contact::Single,240,40);
  if(poll(Contact::Released,0,60).action!=Action::None) return false;
  poll(Contact::Pair,235,80);
  poll(Contact::Pair,209,120);
  poll(Contact::Pair,235,140); // return towards the start before lift-off
  auto result=poll(Contact::Released,0,175);
  if(result.action!=Action::CycleFooter || result.value!=1) return false;
  if(poll(Contact::Released,0,240).action!=Action::None) return false;
  // Only one valid pair report between the initial contact and the tail.
  poll(Contact::Single,98,340); poll(Contact::Pair,105,367);
  poll(Contact::Single,172,392); poll(Contact::Single,223,416);
  result=poll(Contact::Released,0,445);
  if(result.action!=Action::CycleFooter || result.value!=-1) return false;
  // Spacing alone, even when the lift changes IDs, must never count.
  poll(Contact::Pair,100,550); poll(Contact::Single,160,590);
  g.poll(Contact::Single,player,2,100,150,615,true,240,{});
  if(poll(Contact::Released,0,640).action!=Action::PlayerMute) return false;
  for(int direction=-1; direction<=1; direction+=2) {
    poll(Contact::Single,200,800);
    poll(Contact::Single,200+direction*70,850);
    if(poll(Contact::Released,0,900).action!=Action::None) return false;
    if(poll(Contact::Released,0,921).action!=Action::None) return false;
    if(poll(Contact::Released,0,940).action!=(direction<0?Action::Next:Action::Previous)) return false;
    if(poll(Contact::Released,0,985).action!=Action::None) return false;
  }
  return true;
}
static_assert(horizontalHandover());

// Replay the MSP4031 at rotation 3. A swipe starting on the VU may
// finish on the artwork or cross any transport button without tuning.
constexpr bool singleFingerFooter() {
  constexpr TouchPanel::Frame up{};
  constexpr TouchPanel::Frame start = {1,0x81,24,0x00,110};   // (369,280)
  constexpr TouchPanel::Frame mid = {1,0x81,16,0x00,176};     // (303,272)
  constexpr TouchPanel::Frame end = {1,0x80,225,0x01,41};     // (182,225)
  for (auto view : {View::Player,View::Toolbar,View::InlineVolume}) {
    Gesture g;
    auto poll = [&](const TouchPanel::Frame& report,uint32_t now) {
      const auto s=TouchPanel::decode(report,3,false,480,320);
      return g.poll(s.contact,{view,target(view,s.x,s.y)},s.id,s.x,s.y,now,true,240,s.second);
    };
    poll(up,0);
    if (view == View::InlineVolume) {
      // The visible level captures a horizontal adjustment, even if the
      // finger finishes over the buttons. Never switch footer or station.
      if (poll(start,15).action != Action::None) return false;
      auto quieter = poll(mid,65);
      if (quieter.action != Action::VolumeDrag || quieter.value >= 0) return false;
      g.sentSteps += quieter.value;
      if (poll(end,155).action != Action::VolumeDrag || poll(up,181).action != Action::None) return false;
      continue;
    }
    if(poll(start,15).action!=Action::None || poll(mid,65).action!=Action::None ||
       poll(end,155).action!=Action::None || g.stationSwipe || g.playerVolume) return false;
    const auto left=poll(up,181);
    if(left.action!=Action::CycleFooter || left.value!=1 || poll(up,269).action!=Action::None) return false;
    poll(mid,330);poll(start,378);
    const auto right=poll(up,405);
    if(right.action!=Action::CycleFooter || right.value!=-1 || poll(up,870).action!=Action::None) return false;
  }
  return true;
}
static_assert(singleFingerFooter());

constexpr bool staggeredSwipe() {
  Gesture g;
  g.update(Contact::Released,player,0,0,0,0);
  paired(g,player,250,138,100);
  paired(g,player,188,140,130,62);  // second point still at its initial x
  paired(g,player,150,149,154,77);  // 100 and 23 pixels in the same direction
  paired(g,player,228,151,192,30);  // noisy lift must not lose the direction
  auto cmd=g.update(Contact::Released,player,0,0,0,220);
  if(cmd.action!=Action::CycleFooter || cmd.value!=1) return false;
  paired(g,player,250,138,300);
  paired(g,player,140,140,355,110); // a stationary second finger alone is not a swipe
  if(g.update(Contact::Released,player,0,0,0,380).action!=Action::None) return false;
  paired(g,player,250,138,450);
  paired(g,player,134,141,490,141); // asymmetric pinch
  return g.update(Contact::Released,player,0,0,0,530).action==Action::None;
}
static_assert(staggeredSwipe());

constexpr bool guideSwipes() {
  Gesture g;
  Target tip{View::Player,guideTarget(300,270)};
  g.update(Contact::Released,tip,0,0,0,0);
  g.update(Contact::Single,tip,1,300,270,100,false);
  if(g.update(Contact::Single,tip,1,175,268,131,false).action!=Action::None) return false;
  if(g.update(Contact::Released,player,0,0,0,168).action!=Action::GuideNext) return false;
  g.update(Contact::Single,tip,1,170,290,255,false);
  if(g.update(Contact::Single,player,1,175,160,287).action!=Action::None) return false;
  return g.update(Contact::Released,player,0,0,0,326).action==Action::None;
}
static_assert(guideSwipes());
static_assert(guideTarget(33,255)==Action::GuidePrevious && guideTarget(436,264)==Action::DismissGuide);
static_assert(guideTarget(230,150)==Action::Reveal);
static_assert(turnGuide(0,Action::GuidePrevious)==4 && turnGuide(4,Action::GuideNext)==0);

constexpr bool eqGeometry() {
  for (bool ten : {false,true}) {
    for (int band = 0; band < Eq::count(ten); ++band) {
      int x = (Eq::left(band, ten) + Eq::left(band + 1, ten)) / 2;
      if (Eq::bandAt(x,ten) != band || Eq::target(x,242,ten) != Action::EqSelect) return false;
      for (int db = -12; db <= Eq::maximum(ten); ++db) {
        int y = Eq::thumb(db,ten);
        if (Eq::target(x,y,ten) != Action::EqDrag || Eq::gain(y,ten) != db) return false;
        if (Eq::gain((y * 240 + 160) / 320 * 320 / 240,ten) != db) return false;
      }
    }
  }
  for (int i=0; i<Eq::perPage; ++i) {
    auto r = Eq::preset(i);
    if (Eq::presetAt(r.x + 10,r.y + 10) != i) return false;
  }
  return target(View::Settings,370,28) == Action::Equalizer &&
         Eq::target(350,28,true) == Action::EqPresets && Eq::target(350,28,false) == Action::EqReset &&
         Eq::target(60,285,true) == Action::EqLess && Eq::target(420,285,true) == Action::EqMore;
}
static_assert(eqGeometry());

constexpr bool eqContact() {
  Gesture gesture;
  gesture.consumed = false;
  const Target band{View::Equalizer,Action::EqDrag,3}, neighbour{View::Equalizer,Action::EqDrag,4};
  auto cmd = gesture.update(Contact::Single,band,1,175,145,100);
  if (cmd.action != Action::EqDrag) return false;
  cmd = gesture.update(Contact::Single,neighbour,1,210,82,120);
  if (cmd.action != Action::EqDrag || gesture.start.item != 3 || cmd.value != 82) return false;
  cmd = gesture.update(Contact::Released,neighbour,-1,0,0,131);
  if (cmd.action != Action::EqCommit || cmd.value != 82) return false;
  if (gesture.update(Contact::Released,neighbour,-1,0,0,160).action != Action::None) return false;
  gesture.update(Contact::Single,band,1,175,105,200);
  gesture.update(Contact::Single,neighbour,1,245,80,220);
  if (!gesture.consumed || gesture.update(Contact::Released,band,-1,0,0,240).action != Action::None) return false;
  gesture.update(Contact::Single,band,1,180,132,260);
  return gesture.update(Contact::Released,player,-1,0,0,280).action == Action::None;
}
static_assert(eqContact());

constexpr bool eqAdjustments() {
  Eq::Editor e;
  using Eq::Send;
  if (e.drag(7,50,false,100) != Send::Preview || e.value() != 12 || e.step(1) != Send::None) return false;
  if (e.drag(7,180,false,108) != Send::None || e.drag(7,180,false,162) != Send::Preview) return false;
  if (e.cancel() != Send::Restore || e.value() || e.cancel() != Send::None) return false;
  if (e.drag(7,212,false,201) != Send::Preview || e.drag(7,212,true,226) != Send::Commit) return false;
  if (e.value() != -12 || e.step(-1) != Send::None || e.step(1) != Send::Commit || e.value() != -11) return false;
  e.curve.graphic.enabled = false;
  if (e.drag(1,72,false,300) != Send::Preview || e.value() != 6 || e.step(1) != Send::None) return false;
  return e.drag(1,Eq::thumb(0,false),true,325) == Send::Restore && e.curve.graphic.gains[7] == -11;
}
static_assert(eqAdjustments());
