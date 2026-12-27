#pragma once
#include <stdint.h>

namespace FooterVolume {
constexpr uint32_t TransitionMs = 180, HoldMs = 1100;

struct Motion {
  bool active = false, presented = false;
  uint32_t openedAt = 0, touchedAt = 0, holdMs = HoldMs;

  constexpr uint32_t progress(uint32_t now) const {
    const uint32_t age = now - touchedAt;
    if (age >= holdMs + TransitionMs) return 0;
    const uint32_t entering = now - openedAt;
    const uint32_t limit = age > holdMs ? holdMs + TransitionMs - age : TransitionMs;
    return entering < limit ? entering : limit;
  }

  constexpr void touch(uint32_t now) {
    if (presented && now - touchedAt > holdMs) openedAt = now - progress(now);
    active = true;
    touchedAt = now;
  }

  // Called only when the artwork has made room for the first visible frame.
  constexpr int frame(uint32_t now) {
    if (!active) return 0;
    if (!presented) {
      presented = true;
      touchedAt = openedAt = now;
    }
    if (now - touchedAt >= holdMs + TransitionMs) {
      *this = {};
      return 0;
    }
    const uint32_t t = progress(now) * 255 / TransitionMs;
    return t * t * (765 - 2 * t) / (255 * 255);
  }
};

// Only the LCD task owns the animation. The entry and exit clocks start
// after the cover has made room, even with the footer configured as Off.
struct Feedback : Motion {
  static constexpr uint32_t ExternalMs = 2000, TouchMs = 3000, ToolbarMs = 5000;
  bool fromToolbar = false;
  int initialLevel = -1;

  constexpr void show(uint32_t now, int previous, bool fromTouch, bool toolbar = false) {
    if (!active) initialLevel = previous;
    touch(now);
    fromToolbar = fromToolbar || toolbar;
    holdMs = fromToolbar ? ToolbarMs : fromTouch ? TouchMs : ExternalMs;
  }

  constexpr int frame(uint32_t now) {
    const int mix = Motion::frame(now);
    if (!active) *this = {};
    return mix;
  }
};

// Units are 1/256 of a column. Follow the leading bar during a drag,
// then sweep once on release. No frame-count dependency or queued sweeps.
struct Glint {
  static constexpr uint32_t SweepMs = 420, FadeMs = 260;
  uint32_t since = 0;
  int level = -1, from = 0;
  bool falling = false, tracking = false;

  constexpr void update(uint32_t now, int previous, int next, bool dragging) {
    if (level != next || (tracking && !dragging)) {
      if (level < 0 || level != next) {
        from = level < 0 ? previous : level;
        falling = next < from;
      } else from = next;
      since = now;
      level = next;
    }
    tracking = dragging;
  }

  constexpr int visibleUnits(uint32_t now, int units, int count) const {
    const uint32_t age = now - since;
    if (tracking || age >= FadeMs) return units;
    if (!level) return (from * count * 256 / 100) * int(FadeMs - age) / int(FadeMs);
    if (!from) return units * int(age) / int(FadeMs);
    return units;
  }

  constexpr int highlight(uint32_t now, int center, int units) const {
    const uint32_t age = now - since;
    if (!units || (!tracking && age >= SweepMs)) return 0;
    const int end = units > 128 ? units - 128 : 0;
    const int pos = tracking || !level ? end :
        end * (falling ? int(SweepMs - age) : int(age)) / int(SweepMs);
    const int distance = center > pos ? center - pos : pos - center;
    return distance >= 384 ? 0 : (384 - distance) * 220 / 384;
  }
};

// Keep the physical left-to-right order when the two halves of a classic VU
// are indexed outwards from the centre.
constexpr int liveIndex(int column, int count, bool classic) {
  return classic && column < count / 2 ? count / 2 - 1 - column : column;
}

constexpr int interpolate(int from, int to, int mix) {
  return (from * (255 - mix) + to * mix + 127) / 255;
}
}
