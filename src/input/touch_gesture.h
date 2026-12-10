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
  bool down = false, consumed = true, travelled = false, playerVolume = false;
  Target start, last;
  int id = -1, startX = 0, startY = 0, dx = 0, dy = 0, sentSteps = 0;

  constexpr Command onRelease(const Target& screen) const {
    if (!down || consumed || !start.sameScreen(screen)) return {Action::None};
    if (start.action == Action::StationRow && (dy >= 30 || dy <= -30) &&
        (dy < 0 ? -dy : dy) > (dx < 0 ? -dx : dx))
      return {Action::Browse, dy < 0 ? 1 : -1, start.request, start.revision};
    if (travelled || start.action != last.action || start.item != last.item ||
        start.action == Action::VolumeDrag || (start.action == Action::StationRow && start.item < 0))
      return {Action::None};
    return {start.action, start.item, start.request, start.revision};
  }

  constexpr Command update(Contact contact, Target hit, int finger, int x, int y) {
    if (contact == Contact::Released) {
      Command command = onRelease(hit);
      down = false;
      consumed = false;
      return command;
    }
    if (contact == Contact::Cancel) consumed = true;
    if (consumed) return {Action::None};
    if (!down) {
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
    const bool playerSurface = start.view == View::Player || start.view == View::InlineVolume || (start.view == View::Toolbar &&
        (startY < toolbarButtons[0].rect.y || start.action == Action::Volume));
    if (playerSurface && (playerVolume || moved(dx, dy))) {
      travelled = true;
      const int vertical = dy < 0 ? -dy : dy, horizontal = dx < 0 ? -dx : dx;
      // Commit to one axis per contact. A horizontal or diagonal swipe must
      // never become a tap or start changing the volume halfway across the LCD.
      if (!playerVolume && horizontal * 3 > vertical * 2) consumed = true;
      if (consumed || (!playerVolume && vertical < 12)) return {Action::None};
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
