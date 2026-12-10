#pragma once

#include <stdint.h>

namespace TouchControls {
enum class View { Player, Toolbar, InlineVolume, Settings, FooterChoices, ThemeChoices, VolumeFeedback, Volume, Stations, Standby, Disabled };
enum class Contact { Released, Single, Cancel };
enum class Action {
  None, Reveal, Dismiss, DismissGuide, Back, Previous, TogglePlay, Next, Stations, Volume, Settings,
  FooterChoices, ThemeChoices, SelectChoice, ToggleLed,
  Quieter, Louder, Mute, VolumeDrag, PlayerVolume, StationRow, HoldList, Browse, Wake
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
  {Action::FooterChoices, {18, 68, 444, 68}}, {Action::ThemeChoices, {18, 146, 444, 68}},
  {Action::ToggleLed, {18, 224, 444, 68}}
};
constexpr Rect backButton{4, 4, 64, 54};
constexpr Rect choiceRect(View view, int index) {
  const bool theme = view == View::ThemeChoices;
  return {18 + (index % 2) * 226, 64 + (index / 2) * (theme ? 79 : 50), 218, theme ? 69 : 46};
}
constexpr int choiceAt(View view, int x, int y) {
  const int count = view == View::ThemeChoices ? 6 : 9;
  for (int i = 0; i < count; ++i) if (choiceRect(view, i).contains(x, y)) return i;
  return -1;
}
constexpr Button volumeButtons[] = {
  {Action::Back, backButton}, {Action::Mute, {412, 4, 64, 54}},
  {Action::Quieter, {18, 218, 80, 58}}, {Action::Louder, {382, 218, 80, 58}}
};
constexpr Rect dragArea{20, 118, 440, 88};
constexpr Rect footerVolumeValue{380, 248, 100, 64};
constexpr Rect guideClose{414, 246, 60, 72};
template<unsigned N>
constexpr Action buttonAt(const Button (&buttons)[N], int x, int y) {
  for (const auto& button : buttons) if (button.rect.contains(x, y)) return button.action;
  return Action::None;
}
constexpr Action target(View view, int x, int y) {
  switch (view) {
    case View::Player: return Action::Reveal;
    case View::Toolbar: return y < 246 ? Action::Dismiss : buttonAt(toolbarButtons, x, y);
    case View::Settings: return backButton.contains(x, y) ? Action::Back : buttonAt(settingsRows, x, y);
    case View::FooterChoices:
    case View::ThemeChoices:
      if (backButton.contains(x, y)) return Action::Back;
      return choiceAt(view, x, y) >= 0 ? Action::SelectChoice : Action::None;
    case View::VolumeFeedback: return Action::Volume;
    case View::Volume: return dragArea.contains(x, y) ? Action::VolumeDrag : buttonAt(volumeButtons, x, y);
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
