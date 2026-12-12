#pragma once

#include "../config/hardware_config.h"

#if HAS_TOUCH
#include "touch_controls.h"
namespace TouchPanel {
using TouchControls::Contact;
struct Sample {
  Contact contact;
  int x = 0, y = 0;
  int id = -1;
  TouchControls::Point second{};
};
constexpr TouchControls::Point decodePoint(const uint8_t* point, int rotation, bool mirror, int width, int height) {
  // Pn_XH[7:6]: down, lift, contact, reserved. A lifted finger may
  // still occupy slot 1 while the remaining contact is in slot 2.
  if ((point[0] & 0x40) || (point[2] >> 4) == 15) return {};
  const int rawX = ((point[0] & 15) << 8) | point[1];
  const int rawY = ((point[2] & 15) << 8) | point[3];
  int x = rotation & 1 ? rawY : rawX;
  int y = rotation & 1 ? rawX : rawY;
  if (rotation == 2 || rotation == 3) x = width - 1 - x;
  if (rotation == 1 || rotation == 2) y = height - 1 - y;
  if (mirror) x = width - 1 - x;
  if (x < 0 || x >= width || y < 0 || y >= height) return {};
  return {x, y, point[2] >> 4};
}
// TD_STATUS at 0x02, then X/Y at 0x03 and 0x09 with a six-byte stride.
// Read both points atomically. Their order may change between reports.
using Frame = uint8_t[11];
constexpr Sample decode(const Frame& frame, int rotation, bool mirror, int width, int height) {
  const uint8_t count = frame[0] & 0x0f;
  if (!count) return {Contact::Released};
  if (count > 2) return {Contact::Cancel};
  auto a = decodePoint(frame + 1, rotation, mirror, width, height);
  if (count == 1) {
    if (a.id < 0 && (frame[1] & 0x40) && (frame[7] >> 6) == 2)
      a = decodePoint(frame + 7, rotation, mirror, width, height);
    if (a.id < 0) return {Contact::Unstable};
    return {Contact::Single, a.x, a.y, a.id};
  }
  const auto b = decodePoint(frame + 7, rotation, mirror, width, height);
  if (a.id < 0 || b.id < 0 || a.id == b.id) return {Contact::Unstable};
  return a.id < b.id ? Sample{Contact::Pair, a.x, a.y, a.id, b} : Sample{Contact::Pair, b.x, b.y, b.id, a};
}
struct Diagnostics {
  const char* status;
  int chipId, vendorId, otherAddress;
  uint32_t frames, errors, contacts, invalidPoints, pairedFrames;
  uint32_t invalidPairs, pairMutes, pairBrightness, pairViews, pairRejected;
  uint32_t stationSwipes, footerSwipes;
  const char* lastPair;
  int lastX, lastY;
};
Diagnostics diagnostics();
void recordPair(const char* result, TouchControls::Action action);
void recordSwipe(TouchControls::Action action);
bool begin();
bool retry();
Sample read();
}
#endif
