#pragma once

#include <stdint.h>

namespace TouchControls {
enum class View { Player, Toolbar, InlineVolume, Settings, FooterChoices, ThemeChoices, Brightness, Stations, Standby, Disabled };
// Incomplete FT6x36 reports can occur between valid points at lift-off.
// Keep them separate from a bus failure or an unsupported third finger.
enum class Contact { Released, Single, Pair, Unstable, Cancel };
struct Point { int x = 0, y = 0, id = -1; };
enum class Action {
  None, Reveal, Dismiss, DismissGuide, GuidePrevious, GuideNext, Back, Previous, TogglePlay, Next, Stations, Volume, Settings,
  FooterChoices, FooterGroup, ThemeChoices, SelectChoice, ToggleLed, ToggleInvert, Brightness, BrightnessMode, BrightnessDrag,
  Quieter, Louder, Mute, VolumeDrag, PlayerVolume, PlayerMute, PreviewBrightness, CommitBrightness, CycleFooter,
  StationRow, HoldList, Browse, Wake
};
struct Rect {
  int x, y, w, h;
  constexpr bool contains(int px, int py) const {
    return px >= x && px < x + w && py >= y && py < y + h;
  }
};
struct Button { Action action; Rect rect; };
// Logical coordinates shared by painting and hit testing.
constexpr Button toolbarButtons[] = {
  {Action::Previous, {12, 246, 76, 72}}, {Action::TogglePlay, {88, 246, 76, 72}},
  {Action::Next, {164, 246, 76, 72}}, {Action::Stations, {240, 246, 76, 72}},
  {Action::Volume, {316, 246, 76, 72}}, {Action::Settings, {392, 246, 76, 72}}
};
constexpr Button settingsRows[] = {
  {Action::FooterChoices, {18, 62, 444, 46}}, {Action::ThemeChoices, {18, 112, 444, 46}},
  {Action::Brightness, {18, 162, 444, 46}}, {Action::ToggleInvert, {18, 212, 444, 46}},
  {Action::ToggleLed, {18, 262, 444, 46}}
};
constexpr Rect backButton{4, 4, 64, 54};
constexpr Rect themeRect(int i) {
  return {18 + (i % 2) * 226, 64 + (i / 2) * 79, 218, 69};
}
// Indices in TouchSettings::footers. Off is a direct action below the groups.
constexpr int footerGroups[][3] = {{0, 1, 5}, {2, 3, 4}, {6, 7, -1}};
constexpr int footerOff = 8;
constexpr Rect footerGroupRect(int i) { return {18, 64 + 62 * i, 174, 56}; }
constexpr Rect footerOptionRect(int row) { return {204, 64 + 83 * row, 258, 76}; }
constexpr int footerGroupFor(int choice) {
  for (int group = 0; group < 3; ++group)
    for (int item : footerGroups[group]) if (item >= 0 && item == choice) return group;
  return 0;
}
constexpr int footerGroupAt(int x, int y) {
  for (int i = 0; i < 3; ++i) if (footerGroupRect(i).contains(x, y)) return i;
  return -1;
}
constexpr int choiceAt(View view, int x, int y, int group = 0) {
  if (view == View::ThemeChoices) {
    for (int i = 0; i < 6; ++i) if (themeRect(i).contains(x, y)) return i;
  } else if (view == View::FooterChoices) {
    if (footerGroupRect(3).contains(x, y)) return footerOff;
    if (group >= 0 && group < 3)
      for (int row = 0; row < 3; ++row) if (footerOptionRect(row).contains(x, y)) return footerGroups[group][row];
  }
  return -1;
}
constexpr Rect brightnessModeRect(int i) { return {18 + 226 * i, 64, 218, 52}; }
constexpr int brightnessModeAt(int x, int y) {
  return brightnessModeRect(0).contains(x,y) ? 0 : brightnessModeRect(1).contains(x,y) ? 1 : -1;
}
// Row 0 is manual. Rows 1 and 2 use the existing day/night schedule.
constexpr int brightnessY(int row) { return row == 0 ? 226 : row == 1 ? 180 : 274; }
constexpr int brightnessRowAt(int x, int y, bool scheduled) {
  if (x < 12 || x >= 468) return -1;
  for (int row = scheduled ? 1 : 0; row <= (scheduled ? 2 : 0); ++row)
    if (y >= brightnessY(row) - 25 && y <= brightnessY(row) + 25) return row;
  return -1;
}
constexpr int brightnessLeft = 36, brightnessWidth = 408, brightnessMin = 13;
constexpr int brightnessValue(int x) {
  return x <= brightnessLeft ? brightnessMin : x >= brightnessLeft + brightnessWidth ? 255 :
      brightnessMin + ((x - brightnessLeft) * (255 - brightnessMin) + brightnessWidth / 2) / brightnessWidth;
}
constexpr int brightnessThumb(int value) {
  return brightnessLeft + (value <= brightnessMin ? 0 :
      ((value - brightnessMin) * brightnessWidth + (255 - brightnessMin) / 2) / (255 - brightnessMin));
}
constexpr int dragBrightness(int initial, int dy) {
  const int travel = dy < -10 ? -dy - 10 : dy > 10 ? 10 - dy : 0;
  const int level = initial + travel * (255 - brightnessMin) / 180;
  return level < brightnessMin ? brightnessMin : level > 255 ? 255 : level;
}
// The same logical centres drive both the pill and its hit areas. The row
// stays entirely in the metadata column, above the footer swipe region.
constexpr Button volumeButtons[] = {
  {Action::Quieter, {228, 163, 72, 66}}, {Action::Mute, {300, 163, 72, 66}},
  {Action::Louder, {372, 163, 72, 66}}
};
constexpr Rect volumeRail{228, 166, 216, 60};
constexpr Rect volumeTrack{0, 246, 480, 74};
constexpr bool volumeStep(Action a) { return a == Action::Quieter || a == Action::Louder; }
constexpr bool volumeButtonAction(Action a) { return volumeStep(a) || a == Action::Mute; }
// Cycle related styles together, in both directions. Values are footer choice IDs.
constexpr int cycleFooter(int selected, int direction) {
  constexpr int order[] = {0, 2, 3, 4, 1, 5, 6, 7, footerOff};
  constexpr int count = sizeof(order) / sizeof(order[0]);
  for (int i = 0; i < count; ++i)
    if (order[i] == selected) return order[(i + count + (direction < 0 ? -1 : 1)) % count];
  return order[0];
}
constexpr Rect guideClose{414, 246, 60, 72};
// The bottom quarter remains reachable even with the footer hidden.
constexpr int footerSwipeTop = 240;
constexpr int guidePages = 5;
constexpr Action guideTarget(int x, int y) {
  if (y < toolbarButtons[0].rect.y) return Action::Reveal;
  if (x >= guideClose.x) return Action::DismissGuide;
  return x < 60 ? Action::GuidePrevious : Action::GuideNext;
}
constexpr bool inGuide(Action action) {
  return action == Action::GuideNext || action == Action::GuidePrevious || action == Action::DismissGuide;
}
constexpr int turnGuide(int page, Action action) {
  return (page + (action == Action::GuideNext ? 1 : guidePages - 1)) % guidePages;
}
template<unsigned N>
constexpr Action buttonAt(const Button (&buttons)[N], int x, int y) {
  for (const auto& button : buttons) if (button.rect.contains(x, y)) return button.action;
  return Action::None;
}
constexpr Action target(View view, int x, int y, int group = 0, bool scheduled = false) {
  switch (view) {
    case View::Player: return Action::Reveal;
    case View::Toolbar: return y < 246 ? Action::Dismiss : buttonAt(toolbarButtons, x, y);
    case View::Settings: return backButton.contains(x, y) ? Action::Back : buttonAt(settingsRows, x, y);
    case View::Brightness:
      if (backButton.contains(x, y)) return Action::Back;
      if (brightnessModeAt(x, y) >= 0) return Action::BrightnessMode;
      return brightnessRowAt(x, y, scheduled) >= 0 ? Action::BrightnessDrag : Action::None;
    case View::FooterChoices:
    case View::ThemeChoices:
      if (backButton.contains(x, y)) return Action::Back;
      if (view == View::FooterChoices && footerGroupAt(x, y) >= 0) return Action::FooterGroup;
      return choiceAt(view, x, y, group) >= 0 ? Action::SelectChoice : Action::None;
    case View::InlineVolume:
      if (volumeTrack.contains(x, y)) return Action::VolumeDrag;
      if (const auto button = buttonAt(volumeButtons, x, y); button != Action::None) return button;
      return Action::Dismiss;
    case View::Standby: return Action::Wake;
    default: return Action::None;
  }
}
constexpr int dragSteps(int dx) { return dx / 4; }
constexpr int playerVolumeSteps(int dy) {
  return dy < -12 ? (-dy - 12) / 4 : dy > 12 ? -(dy - 12) / 4 : 0;
}
constexpr bool moved(int dx, int dy) { return dx < -9 || dx > 9 || dy < -9 || dy > 9; }

struct Command {
  Action action;
  int value = 0;
  uint32_t pickerRequest = 0;
  uint32_t revision = 0;
};
}
