#pragma once

#include "touch_controls.h"
#include "../audio/eq_settings.h"

namespace TouchControls::Eq {
// Same order and gains as the factory buttons in data/ui.js.
constexpr GraphicEq::Bands factory[] = {
  {0,0,0,0,0,0,0,0,0,0},
  {-1,1,2,3,2,0,-1,1,2,2},
  {4,3,2,0,-2,-1,2,3,4,3},
  {5,4,2,0,-2,0,1,3,4,2},
  {2,2,1,0,-1,1,2,2,1,2},
  {2,1,0,0,-1,-1,0,1,2,3},
  {-7,-5,-3,-1,2,3,4,2,0,-2},
  {5,5,4,2,0,0,0,0,0,0}
};
static_assert(sizeof(factory) / sizeof(factory[0]) == perPage);

enum class Send { None, Preview, Commit, Restore };

struct Editor {
  GraphicEq::Controls curve;
  int selected = 0, page = 0;
  bool dragging = false, previewed = false, pending = false;
  int initial = 0, sent = 0;
  uint32_t sentAt = 0;

  constexpr bool ten() const { return curve.graphic.enabled; }
  constexpr int8_t& value() { return curve.band(selected); }
  bool sync(const GraphicEq::Controls& live, uint32_t now) {
    if (dragging) return false;
    if (curve == live) { pending = false; return false; }
    // Let the player consume the release command before accepting an older
    // web snapshot. Never stay stuck if a command was superseded.
    if (pending && now - sentAt < 500) return false;
    if (ten() != live.graphic.enabled) selected = 0;
    curve = live;
    pending = false;
    return true;
  }
  constexpr Send drag(int band, int y, bool release, uint32_t now) {
    if (band < 0 || band >= count(ten())) return Send::None;
    if (!dragging) {
      selected = band;
      initial = sent = value();
      dragging = true;
      previewed = false;
    }
    value() = gain(y, ten());
    if (release) {
      dragging = false;
      if (value() != initial) return Send::Commit;
      return previewed ? Send::Restore : Send::None;
    }
    if (sent == value() || (previewed && now - sentAt < 55)) return Send::None;
    sent = value();
    previewed = true;
    sentAt = now;
    return Send::Preview;
  }
  constexpr Send cancel() {
    if (!dragging) return Send::None;
    value() = initial;
    dragging = false;
    return previewed ? Send::Restore : Send::None;
  }
  constexpr Send step(int delta) {
    const int next = value() + delta;
    if (next < -12 || next > maximum(ten())) return Send::None;
    value() = next;
    return Send::Commit;
  }
};
} // namespace TouchControls::Eq
