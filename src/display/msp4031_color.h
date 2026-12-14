#pragma once
#include <stdint.h>

namespace Msp4031Color {
// Matched on the MSP4031 at gamma step 3. Black offset is zero and the
// three RGB gains are unity, so one tone curve serves all three channels.
// The radio continues to control the backlight independently.
constexpr int Contrast = 115;
constexpr int Saturation = 135;
constexpr int ColorLight = 105;

// Precompute the small tables with the same rounding as the panel preview.
// No per-frame setup, floating point in the pixel loop or image-sized copy.
struct Curve {
  uint8_t tone[256]{};
  uint16_t gain[256]{};

  constexpr Curve() {
    for (int i = 0; i < 256; ++i) {
      const float x = i / 255.0f;
      const float u = 2 * x - 1;
      const float y = x + (Contrast - 100) * .005f * u * (1 - u * u);
      tone[i] = static_cast<uint8_t>(255 * y + .5f);
      gain[i] = 256 + (ColorLight - 100) * i * 256 / 25500;
    }
  }
};
inline constexpr Curve curve{};

constexpr int clip(int x) { return x < 0 ? 0 : x > 255 ? 255 : x; }

constexpr int mix(int value, int luma, int gain) {
  constexpr int sat = (Saturation * 256 + 50) / 100;
  const int channel = clip((luma * 256 + (value - luma) * sat + 128) >> 8);
  return clip((channel * gain + 128) >> 8);
}

// Input and output are host-order RGB565. Apply the correction once, as the
// final pixels leave the display driver, including sprites and album art.
constexpr uint16_t correct(uint16_t pixel) {
  int r = pixel >> 11, g = (pixel >> 5) & 63, b = pixel & 31;
  r = (r << 3) | (r >> 2);
  g = (g << 2) | (g >> 4);
  b = (b << 3) | (b >> 2);
  const int hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
  const int lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
  // Equal 8-bit grays can differ by up to four codes after RGB565 packing.
  if (hi - lo > 4) {
    const int gain = curve.gain[hi - lo];
    const int luma = (54 * r + 183 * g + 19 * b + 128) >> 8;
    r = mix(r, luma, gain);
    g = mix(g, luma, gain);
    b = mix(b, luma, gain);
  }
  return ((curve.tone[r] >> 3) << 11) | ((curve.tone[g] >> 2) << 5) | (curve.tone[b] >> 3);
}

constexpr uint16_t correctWire(uint16_t pixel) {
  return __builtin_bswap16(correct(__builtin_bswap16(pixel)));
}
}  // namespace Msp4031Color
