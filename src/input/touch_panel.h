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
};
constexpr Sample decode(const uint8_t (&frame)[5], int rotation, bool mirror, int width, int height) {
  const uint8_t count = frame[0] & 0x0f; // TD_STATUS uses only the low four bits.
  if (count == 0) return {Contact::Released};
  if (count != 1) return {Contact::Cancel};
  const int rawX = ((frame[1] & 15) << 8) | frame[2];
  const int rawY = ((frame[3] & 15) << 8) | frame[4];
  int x = rotation & 1 ? rawY : rawX;
  int y = rotation & 1 ? rawX : rawY;
  if (rotation == 2 || rotation == 3) x = width - 1 - x;
  if (rotation == 1 || rotation == 2) y = height - 1 - y;
  if (mirror) x = width - 1 - x;
  if (x < 0 || x >= width || y < 0 || y >= height) return {Contact::Cancel};
  return {Contact::Single, x, y, frame[3] >> 4};
}
struct Diagnostics {
  const char* status;
  int chipId, vendorId, otherAddress;
  uint32_t frames, errors, contacts, invalidPoints;
  int lastX, lastY;
};
Diagnostics diagnostics();
bool begin();
bool retry();
Sample read();
}
#endif
