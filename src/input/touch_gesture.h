#pragma once
#include "touch_controls.h"

namespace TouchControls {
// Capture the original target through release. A wake or stale station row
// consumes the whole contact, even if the screen changes underneath.
struct Target {
  View view = View::Disabled;
  Action action = Action::None;
  int item = -1; // Stable station ID or setting choice captured on touch-down.
  uint32_t request = 0, revision = 0;
  constexpr bool sameScreen(const Target& other) const {
    return view == other.view && request == other.request && revision == other.revision;
  }
};

// Capture the pair until all fingers lift. Flags, IDs and slots can change
// as one finger leaves the glass. Never turn the tail into a single gesture.
struct PairGesture {
  enum class Axis { Undecided, Vertical, Horizontal };
  static constexpr uint32_t JoinMs = 190, LiftMs = 210, GapMs = 100, TapMs = 360, SwipeMs = 1050;
  static constexpr int SwipeDistance = 38;
  bool active = false, lifting = false, tap = true, incomplete = false;
  Axis axis = Axis::Undecided;
  Point a, b, tail;
  int dx = 0, dy = 0;
  int leadX = 0, swipe = 0;
  uint32_t liftAt = 0, gapAt = 0;
  const char* failure = nullptr;

  static constexpr int magnitude(int n) { return n < 0 ? -n : n; }
  static constexpr bool onPlayer(View view, int y) {
    return view == View::Player || view == View::InlineVolume ||
           (view == View::Toolbar && y < toolbarButtons[0].rect.y);
  }
  static constexpr bool near(Point p, int x, int y) {
    return magnitude(p.x - x) <= 28 && magnitude(p.y - y) <= 28;
  }
  constexpr void trackSwipe(int x, int y) {
    if (swipe || axis == Axis::Vertical) return;
    if (magnitude(x) >= SwipeDistance && magnitude(x) * 3 >= magnitude(y) * 4) {
      swipe = x < 0 ? 1 : -1;
      axis = Axis::Horizontal;
      tap = false;
    }
  }
  constexpr void lift(Point p, uint32_t now) {
    // Measure only motion *within* the remaining finger's track. The
    // distance between the two fingers must never count as a swipe.
    if (!lifting) {
      lifting = true;
      liftAt = now;
      tail = p;
    } else if (p.id == tail.id && now - liftAt <= GapMs && axis != Axis::Vertical) {
      const int x = p.x - tail.x, y = p.y - tail.y;
      if (magnitude(x) > 16 || magnitude(y) > 16) tap = false;
      if (x && magnitude(x) * 3 >= magnitude(y) * 4 && x * (leadX + dx) >= 0)
        trackSwipe(leadX + dx + x, dy + y);
    }
  }
  constexpr bool move(Point p, Point q) {
    // Keep a qualified swipe through end-of-travel jitter. Execute once,
    // on release, so a cancellation or a screen change can still veto it.
    if (swipe) return true;
    // Match the direction of the line joining the contacts. This assigns
    // the nearest pair of points even if the controller reassigns both IDs.
    if ((q.x - p.x) * (b.x - a.x) + (q.y - p.y) * (b.y - a.y) < 0) {
      const Point swap = p;
      p = q;
      q = swap;
    }
    const int ax = p.x - a.x, bx = q.x - b.x, ay = p.y - a.y, by = q.y - b.y;
    dx = (ax + bx) / 2;
    dy = (ay + by) / 2;
    const int h = magnitude(dx), v = magnitude(dy);
    // Allow some uneven travel during a sweep, but reject pinches.
    const bool across = axis != Axis::Vertical && h * 3 >= v * 4;
    const int spread = 34 + (h + v) / 4;
    if (across && h >= 15) {
      // The leading finger can be one sample ahead. Wait for the second
      // one to follow, without treating that partial report as a tap.
      if (magnitude(ay - by) > 34 + h / 2) return false;
      if (magnitude(ax) < 6 || magnitude(bx) < 6) {
        tap = false;
        dx = dy = 0;
        return true;
      }
      if (ax * bx <= 0) return false;
      // Parallel travel is stronger evidence than constant finger spacing.
      // Keep at least a quarter of the average travel on the slower finger.
      if (magnitude(ax) * 4 < h || magnitude(bx) * 4 < h) {
        tap = false;
        dx = dy = 0;
        return true;
      }
    } else if (magnitude(ax - bx) > spread || magnitude(ay - by) > spread) return false;
    if (magnitude(ax) > 16 || magnitude(bx) > 16 || magnitude(ay) > 16 || magnitude(by) > 16)
      tap = false;
    if (axis == Axis::Undecided) {
      if (v >= 15 && v * 3 >= h * 4 && ay * by > 0) axis = Axis::Vertical;
      else if (h >= 15 && h * 3 >= v * 4 && ax * bx > 0) axis = Axis::Horizontal;
    }
    if (across && h >= 15 && dx * leadX >= 0) trackSwipe(dx + leadX, dy);
    return true;
  }
  constexpr Command release(uint32_t duration) const {
    if (axis == Axis::Undecided && tap && duration <= TapMs) return {Action::PlayerMute};
    if (axis == Axis::Vertical) return {Action::CommitBrightness, dy};
    if (swipe && duration <= SwipeMs) return {Action::CycleFooter, swipe};
    return {Action::None};
  }
};

struct Gesture {
  // Distances are in the same 480 x 320 coordinates as the hit targets.
  static constexpr uint32_t DoubleTapMs = 240, TapMs = 260, SwipeMs = 650;
  static constexpr int TapRadius = 36, SwipeDistance = 56;
  bool down = false, consumed = true, travelled = false, playerVolume = false;
  bool shortcuts = false, stationSwipe = false, footerSwipe = false, pendingTap = false, secondTap = false;
  uint32_t pressedAt = 0, releasedAt = 0;
  static constexpr uint32_t RepeatDelayMs = 430, RepeatMs = 105;
  uint32_t repeatedAt = 0;
  bool repeating = false;
  Target start, last;
  PairGesture pair;
  int id = -1, startX = 0, startY = 0, dx = 0, dy = 0, sentSteps = 0;
  int confirmedX = 0, confirmedY = 0;

  // A fingertip can roll a few pixels just before contact is lost. For
  // small changes keep only the distance covered by two live samples.
  // Fast moves pass through immediately. Release never flushes a sample.
  static constexpr int confirmedMotion(int held, int previous, int current) {
    if (PairGesture::magnitude(current - previous) >= 8) return current;
    if (previous > held && current > held) return previous < current ? previous : current;
    if (previous < held && current < held) return previous > current ? previous : current;
    return held;
  }

  static constexpr bool playerArea(const Target& hit, int y) {
    if (hit.view == View::Player) return hit.action == Action::Reveal;
    return (hit.view == View::Toolbar || hit.view == View::InlineVolume) &&
           y < toolbarButtons[0].rect.y && (hit.action == Action::None || hit.action == Action::Dismiss);
  }
  constexpr bool footerArea() const {
    return startY >= footerSwipeTop && !inGuide(start.action) &&
      (start.view == View::Player || start.view == View::Toolbar || start.view == View::InlineVolume);
  }

  constexpr Command onRelease(const Target& screen, uint32_t now) {
    if (!down || consumed || repeating || !start.sameScreen(screen)) return {Action::None};
    if (start.action == Action::BrightnessDrag)
      return {Action::BrightnessDrag, brightnessValue(startX + confirmedX)};
    if (start.action == Action::EqDrag)
      return {Action::EqCommit, startY + confirmedY};
    const int horizontal = PairGesture::magnitude(confirmedX);
    const int vertical = PairGesture::magnitude(confirmedY);
    if (inGuide(start.action) && travelled) {
      if (horizontal >= 38 && horizontal > vertical * 2)
        return {confirmedX < 0 ? Action::GuideNext : Action::GuidePrevious};
      return {Action::None};
    }
    if (footerSwipe) {
      if (now - pressedAt <= PairGesture::SwipeMs &&
          horizontal >= PairGesture::SwipeDistance && horizontal * 3 >= vertical * 4)
        return {Action::CycleFooter, confirmedX < 0 ? 1 : -1};
      return {Action::None};
    }
    if (stationSwipe) {
      if (now - pressedAt <= SwipeMs && horizontal >= SwipeDistance && horizontal * 2 >= vertical * 3)
        return {confirmedX < 0 ? Action::Next : Action::Previous};
      return {Action::None};
    }
    if (start.action == Action::StationRow && vertical >= 30 && vertical > horizontal)
      return {Action::Browse, confirmedY < 0 ? 1 : -1, start.request, start.revision};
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

  // Set for exactly one poll when a pair ends. Only aggregate outcomes
  // are published by the hardware diagnostics, never the contact history.
  const char* pairResult = nullptr;

  constexpr void rejectPair(const char* reason) {
    consumed = true;
    if (!pair.failure) pair.failure = reason;
  }

  constexpr Command updatePair(Contact contact, Target hit, Point p, Point q, uint32_t now, bool allowed) {
    pendingTap = false;
    if (!pair.active) {
      const bool wake = !consumed && !down && hit.view == View::Standby;
      const bool expired = pair.incomplete && now - pair.gapAt > PairGesture::GapMs;
      pair = {};
      pair.active = true;
      if (consumed || (down && (playerVolume || repeating || (start.action == Action::VolumeDrag && travelled)))) rejectPair("already_claimed");
      else if (expired) rejectPair("bad_report");
      else if (!allowed || !PairGesture::onPlayer(hit.view, p.y) || !PairGesture::onPlayer(hit.view, q.y) ||
               (down && (inGuide(start.action) || !start.sameScreen(hit) || !PairGesture::onPlayer(start.view, startY))))
        rejectPair("screen");
      else if (down && (now - pressedAt > PairGesture::JoinMs ||
               (!PairGesture::near(p, startX + dx, startY + dy) && !PairGesture::near(q, startX + dx, startY + dy))))
        rejectPair("late_join");
      // Station changes have not been dispatched yet. Transfer an early
      // horizontal lead to the pair, but require further movement to act.
      if (down && (stationSwipe || footerSwipe)) {
        pair.leadX = dx;
        pair.tap = false;
        pair.axis = PairGesture::Axis::Horizontal;
      }
      if (!down) pressedAt = now;
      down = true;
      shortcuts = playerVolume = stationSwipe = footerSwipe = false;
      start = hit;
      pair.a = p;
      pair.b = q;
      if (wake) return {Action::Wake};
    }
    if (!allowed || !start.sameScreen(hit)) rejectPair("screen");
    if (contact == Contact::Cancel) rejectPair("cancelled");
    if (pair.incomplete && now - pair.gapAt > PairGesture::GapMs) rejectPair("bad_report");
    if (pair.lifting && now - pair.liftAt > PairGesture::LiftMs) rejectPair("late_lift");
    if (contact == Contact::Released) {
      const auto command = consumed ? Command{Action::None} : pair.release(now - pressedAt);
      pairResult = command.action == Action::PlayerMute ? "mute" :
                   command.action == Action::CommitBrightness ? "brightness" :
                   command.action == Action::CycleFooter ? "footer" :
                   pair.failure ? pair.failure : consumed ? "cancelled" : "no_match";
      down = consumed = false;
      pair = {};
      return command;
    }
    if (consumed) return {Action::None};
    if (contact == Contact::Unstable) {
      if (!pair.incomplete) { pair.incomplete = true; pair.gapAt = now; }
      return {Action::None};
    }
    pair.incomplete = false;
    if (contact == Contact::Single) {
      pair.lift(p, now);
      return {Action::None};
    }
    if (pair.lifting && now - pair.liftAt > PairGesture::GapMs) rejectPair("lost_contact");
    else if (!pair.move(p, q)) rejectPair("spread");
    else {
      pair.lifting = false;
      if (pair.axis == PairGesture::Axis::Vertical) return {Action::PreviewBrightness, pair.dy};
    }
    return {Action::None};
  }

  // Require a second empty report before stepping a station. A short gap
  // between the leading finger and the pair is not a completed swipe.
  bool confirmingSwipe = false;
  uint32_t emptyAt = 0;
  constexpr Command poll(Contact contact, Target hit, int finger, int x, int y,
                         uint32_t now, bool allowShortcuts, uint32_t doubleTapMs, Point second) {
    if (contact == Contact::Released && down && !consumed && stationSwipe &&
        start.sameScreen(hit) && allowShortcuts) {
      if (!confirmingSwipe) { emptyAt = now; confirmingSwipe = true; }
      if (now - emptyAt < 32) return {Action::None};
      now = emptyAt;
    }
    confirmingSwipe = false;
    return update(contact, hit, finger, x, y, now, allowShortcuts, doubleTapMs, second);
  }

  constexpr Command update(Contact contact, Target hit, int finger, int x, int y,
                           uint32_t now = 0, bool allowShortcuts = true, uint32_t doubleTapMs = DoubleTapMs,
                           Point second = {}) {
    pairResult = nullptr;
    if (contact == Contact::Pair || pair.active)
      return updatePair(contact, hit, {x, y, finger}, second, now, allowShortcuts);
    if (contact == Contact::Unstable || pair.incomplete) {
      // An incomplete first report may settle into a pair. It must not
      // dispatch a pending tap, activate a button or start a volume drag.
      pendingTap = false;
      if (!pair.incomplete) { pair.incomplete = true; pair.gapAt = now; }
      if (contact == Contact::Cancel || !allowShortcuts ||
          now - pair.gapAt > PairGesture::GapMs) consumed = true;
      if (contact == Contact::Released) {
        pair = {};
        down = consumed = false;
      }
      return {Action::None};
    }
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
      pendingTap = stationSwipe = footerSwipe = false;
      pressedAt = now;
      repeating = false;
      down = true;
      start = last = hit;
      id = finger;
      startX = x;
      startY = y;
      dx = dy = confirmedX = confirmedY = sentSteps = 0;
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
    // Keep the raw offsets for axis capture, tap cancellation and joining
    // a second finger. Only one-finger drag values use the confirmed path.
    confirmedX = confirmedMotion(confirmedX, dx, x - startX);
    confirmedY = confirmedMotion(confirmedY, dy, y - startY);
    dx = x - startX;
    dy = y - startY;
    if (inGuide(start.action)) {
      travelled |= moved(dx, dy);
      last = hit;
      return {Action::None};
    }
    if (start.action == Action::EqDrag) {
      // Capture one band until release, even if a fingertip strays over its neighbour.
      if (dx < -52 || dx > 52) consumed = true;
      return consumed ? Command{Action::None} : Command{Action::EqDrag, startY + confirmedY};
    }
    if (start.action == Action::BrightnessDrag) {
      // Capture the original track, allow horizontal overshoot at the ends.
      if (dy < -40 || dy > 40 || (hit.action == Action::BrightnessDrag && hit.item != start.item))
        consumed = true;
      return {Action::None};
    }
    if (stationSwipe || footerSwipe) return {Action::None};
    if (volumeButtonAction(start.action)) {
      // Capture the pressed button. Sliding out cancels it, and lifting
      // after a repeat must never send a final extra step.
      if (hit.action != start.action || moved(dx, dy)) consumed = true;
      if (!consumed && volumeStep(start.action) &&
          (repeating ? now - repeatedAt >= RepeatMs : now - pressedAt >= RepeatDelayMs)) {
        repeating = true;
        repeatedAt = now;
        return {start.action};
      }
      return {Action::None};
    }
    if (start.action == Action::VolumeDrag && !playerVolume) {
      // A horizontal stroke on the visible level adjusts it. A vertical
      // stroke can still join the ordinary one-finger volume gesture.
      const int h = PairGesture::magnitude(dx), v = PairGesture::magnitude(dy);
      if (!travelled && moved(dx, dy)) {
        if (h > v) travelled = true;
        else if (v >= 16) playerVolume = true;
        else return {Action::None};
      }
      if (travelled) {
        const int steps = dragSteps(confirmedX);
        return steps == sentSteps ? Command{Action::None} : Command{Action::VolumeDrag, steps - sentSteps};
      }
    }
    // Choose the destination from the original contact, even across a
    // button or the top of the strip. A footer swipe cannot step a station.
    if (footerArea() && !playerVolume && moved(dx, dy)) {
      travelled = true;
      const int h = PairGesture::magnitude(dx), v = PairGesture::magnitude(dy);
      if (h * 3 >= v * 4) {
        footerSwipe = allowShortcuts;
        consumed = !footerSwipe;
        return {Action::None};
      }
      if (v < 16 || v * 3 < h * 4) return {Action::None};
    }
    const bool playerSurface = start.view == View::Player || start.view == View::InlineVolume || (start.view == View::Toolbar &&
        (startY < toolbarButtons[0].rect.y || start.action == Action::Volume));
    if (playerSurface && (playerVolume || moved(dx, dy))) {
      travelled = true;
      const int vertical = dy < 0 ? -dy : dy, horizontal = dx < 0 ? -dx : dx;
      // Commit to one axis per contact. A horizontal or diagonal swipe must
      // never become a tap or start changing the volume halfway across the LCD.
      if (!playerVolume && horizontal * 3 > vertical * 2) {
        stationSwipe = shortcuts && !footerArea() && horizontal * 2 >= vertical * 3;
        consumed = !stationSwipe;
        return {Action::None};
      }
      if (!playerVolume && vertical < 12) return {Action::None};
      playerVolume = true;
      const int steps = playerVolumeSteps(confirmedY);
      return steps == sentSteps ? Command{Action::None} : Command{Action::PlayerVolume, steps - sentSteps};
    }
    travelled |= moved(dx, dy);
    last = hit;
    return {Action::None};
  }
};
}
