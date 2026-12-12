#pragma once
#include "touch_controls.h"

namespace TouchControls {
// Capture the original target through release. A wake, a stale station row or a
// second finger consumes the whole contact, even if the screen changes underneath.
struct Target {
  View view = View::Disabled;
  Action action = Action::None;
  int item = -1; // Stable station ID or setting choice captured on touch-down.
  uint32_t request = 0, revision = 0;
  constexpr bool sameScreen(const Target& other) const {
    return view == other.view && request == other.request && revision == other.revision;
  }
};

struct Gesture {
  // Distances are in the same 480 x 320 coordinates as the hit targets.
  static constexpr uint32_t DoubleTapMs = 240, TapMs = 260, SwipeMs = 650;
  static constexpr int TapRadius = 36, SwipeDistance = 56;
  bool down = false, consumed = true, travelled = false, playerVolume = false;
  bool shortcuts = false, stationSwipe = false, pendingTap = false, secondTap = false;
  uint32_t pressedAt = 0, releasedAt = 0;
  Target start, last;
  int id = -1, startX = 0, startY = 0, dx = 0, dy = 0, sentSteps = 0;

  static constexpr bool playerArea(const Target& hit, int y) {
    if (hit.view == View::Player) return hit.action == Action::Reveal;
    return (hit.view == View::Toolbar || hit.view == View::InlineVolume) &&
           y < toolbarButtons[0].rect.y && (hit.action == Action::None || hit.action == Action::Dismiss);
  }

  constexpr Command onRelease(const Target& screen, uint32_t now) {
    if (!down || consumed || !start.sameScreen(screen)) return {Action::None};
    if (start.action == Action::BrightnessDrag)
      return {Action::BrightnessDrag, brightnessValue(startX + dx)};
    if (stationSwipe) {
      const int distance = dx < 0 ? -dx : dx;
      const int drift = dy < 0 ? -dy : dy;
      if (now - pressedAt <= SwipeMs && distance >= SwipeDistance && distance * 2 >= drift * 3)
        return {dx < 0 ? Action::Next : Action::Previous};
      return {Action::None};
    }
    if (start.action == Action::StationRow && (dy >= 30 || dy <= -30) &&
        (dy < 0 ? -dy : dy) > (dx < 0 ? -dx : dx))
      return {Action::Browse, dy < 0 ? 1 : -1, start.request, start.revision};
    if (travelled || start.action != last.action || start.item != last.item ||
        start.action == Action::VolumeDrag || (start.action == Action::StationRow && start.item < 0))
      return {Action::None};
    if (shortcuts && now - pressedAt <= TapMs) {
      if (secondTap) return {Action::TogglePlay};
      // Defer only a player tap. Do not flash the toolbar or resize the art
      // while a second tap is possible. Buttons still fire on first release.
      pendingTap = true;
      releasedAt = now;
      return {Action::None};
    }
    return {start.action, start.item, start.request, start.revision};
  }

  constexpr Command update(Contact contact, Target hit, int finger, int x, int y,
                           uint32_t now = 0, bool allowShortcuts = true, uint32_t doubleTapMs = DoubleTapMs) {
    if (pendingTap && (!allowShortcuts || contact == Contact::Cancel || !start.sameScreen(hit)))
      pendingTap = false;
    if (pendingTap && now - releasedAt >= doubleTapMs) {
      pendingTap = false;
      if (start.action != Action::None) {
        // A new contact on the old screen cannot press a newly exposed button.
        if (contact == Contact::Single) consumed = true;
        return {start.action};
      }
    }
    if (contact == Contact::Released) {
      Command command = onRelease(hit, now);
      down = false;
      consumed = false;
      return command;
    }
    if (contact == Contact::Cancel) consumed = true;
    if (consumed) return {Action::None};
    if (!down) {
      const int offsetX = x - startX, offsetY = y - startY;
      shortcuts = allowShortcuts && playerArea(hit, y);
      secondTap = pendingTap && shortcuts && offsetX * offsetX + offsetY * offsetY <= TapRadius * TapRadius;
      pendingTap = stationSwipe = false;
      pressedAt = now;
      down = true;
      start = last = hit;
      id = finger;
      startX = x;
      startY = y;
      dx = dy = sentSteps = 0;
      travelled = false;
      playerVolume = false;
      if (hit.view == View::Standby) {
        consumed = true;
        return {Action::Wake};
      }
      if (hit.view == View::Stations) return {Action::HoldList, 0, hit.request};
    }
    if (id != finger || !start.sameScreen(hit)) {
      consumed = true;
      return {Action::None};
    }
    dx = x - startX;
    dy = y - startY;
    if (start.action == Action::BrightnessDrag) {
      // Capture the original track, allow horizontal overshoot at the ends.
      if (dy < -40 || dy > 40 || (hit.action == Action::BrightnessDrag && hit.item != start.item))
        consumed = true;
      return {Action::None};
    }
    if (stationSwipe) return {Action::None}; // Only the release can step a station.
    const bool playerSurface = start.view == View::Player || start.view == View::InlineVolume || (start.view == View::Toolbar &&
        (startY < toolbarButtons[0].rect.y || start.action == Action::Volume));
    if (playerSurface && (playerVolume || moved(dx, dy))) {
      travelled = true;
      const int vertical = dy < 0 ? -dy : dy, horizontal = dx < 0 ? -dx : dx;
      // Commit to one axis per contact. A horizontal or diagonal swipe must
      // never become a tap or start changing the volume halfway across the LCD.
      if (!playerVolume && horizontal * 3 > vertical * 2) {
        stationSwipe = shortcuts && horizontal * 2 >= vertical * 3;
        consumed = !stationSwipe;
        return {Action::None};
      }
      if (!playerVolume && vertical < 12) return {Action::None};
      playerVolume = true;
      const int steps = playerVolumeSteps(dy);
      return steps == sentSteps ? Command{Action::None} : Command{Action::PlayerVolume, steps - sentSteps};
    }
    if (start.action == Action::VolumeDrag && !travelled && moved(dx, dy) &&
        (dy < 0 ? -dy : dy) > (dx < 0 ? -dx : dx)) {
      consumed = true;
      return {Action::None};
    }
    travelled |= moved(dx, dy);
    last = hit;
    if (start.action == Action::VolumeDrag && travelled && dragSteps(dx) != sentSteps)
      return {Action::VolumeDrag, dragSteps(dx) - sentSteps};
    return {Action::None};
  }
};
}
