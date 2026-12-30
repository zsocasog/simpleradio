#pragma once
#include "eq_settings.h"
#include <math.h>

namespace GraphicEq {

// Stereo peaking biquads, one octave apart. For a peak b1 == a1 and
// b2 == a2 - (b0 - 1), so only the difference from dry needs filtering.
// Keeping independent state for L/R also preserves balance and mono mixing.
struct Peak {
  float gain, a1, a2;
  float l1, l2, r1, r2;

  // -Os otherwise emits a function call for each band of every sample.
#if defined(__GNUC__)
  __attribute__((always_inline))
#endif
  inline void run(float& l, float& r) {
    const float x = gain * l, y = gain * r;
    const float dl = x + l1, dr = y + r1;
    l1 = l2 - a1 * dl;
    r1 = r2 - a1 * dr;
    l2 = -x - a2 * dl;
    r2 = -y - a2 * dr;
    l += dl;
    r += dr;
  }

  float power(float cosine, float sine) const {
    const float re = (1.f + a2) * cosine + a1;
    const float im = (1.f - a2) * sine;
    const float out = im + 2.f * gain * sine;
    return (re * re + out * out) / (re * re + im * im);
  }
};

class Bank {
public:
  void prepare(const Bands& bands, uint32_t rate) {
    count = 0;
    trim = 1.f;
    if (rate < 8000 || rate > 192000) return;
    constexpr float tau = 6.28318530718f;
    const float first = tau * 31.25f / rate;
    for (int i = 0; i < BandCount; ++i) {
      if (!bands[i] || 62.5f * (1 << i) >= rate) continue;
      const float w = first * (1 << i);
      const float a = powf(10.f, bands[i] / 40.f);
      const float alpha = sinf(w) * 0.35355339f; // Q = sqrt(2)
      const float norm = 1.f / (1.f + alpha / a);
      Peak& p = peaks[count++];
      p = {};
      p.gain = alpha * (a - 1.f / a) * norm;
      p.a1 = -2.f * cosf(w) * norm;
      p.a2 = (1.f - alpha / a) * norm;
    }
    // Allow room for overlapping boosts, not just the tallest slider.
    // These calculations run once per changed curve, never per sample.
    float maximum = 1.f;
    for (int i = 0; i < BandCount; ++i) {
      if (bands[i] <= 0 || 62.5f * (1 << i) >= rate) continue;
      for (float scale : {0.84089642f, 1.f, 1.18920712f, 1.41421356f}) {
        const float w = first * (1 << i) * scale;
        if (w >= tau * .5f) continue;
        const float c = cosf(w), s = sinf(w);
        float power = 1.f;
        for (int j = 0; j < count; ++j) power *= peaks[j].power(c, s);
        if (power > maximum) maximum = power;
      }
    }
    if (maximum > 1.f) trim = .975f / sqrtf(maximum);
  }

  inline void run(float& l, float& r) {
    l *= trim; r *= trim;
    for (int i = 0; i < count; ++i) peaks[i].run(l, r);
  }

  // Keep one stereo filter's coefficients and delay lines in registers for
  // a whole block. Each frame still traverses the cascade in the same order.
#if defined(__GNUC__) && !defined(__clang__)
  __attribute__((optimize("O2")))
#endif
  void filterBlock(float* stereo, int frames) {
    for (int i = 0; i < count; ++i) {
      Peak peak = peaks[i];
      for (int j = 0; j < frames * 2; j += 2) peak.run(stereo[j], stereo[j + 1]);
      peaks[i].l1 = peak.l1;
      peaks[i].l2 = peak.l2;
      peaks[i].r1 = peak.r1;
      peaks[i].r2 = peak.r2;
    }
  }
  bool flat() const { return count == 0; }
  int activeBands() const { return count; }
  float preamp() const { return trim; }

private:
  Peak peaks[BandCount]{};
  int count = 0;
  float trim = 1.f;
};

class Processor {
public:
  int activeBands() const { return banks[current].activeBands(); }
  // Called only on the decoder task. A new stream discards all filter tails.
  void update(const Settings& settings, uint32_t rate, bool newStream) {
    const bool reset = newStream || !settings.enabled || !enabled;
    enabled = settings.enabled;
    const int next = 1 - current;
    banks[next].prepare(enabled ? settings.gains : Bands{}, rate);
    current = next;
    remaining = reset || (banks[0].flat() && banks[1].flat()) ? 0 : rate / 100;
    step = remaining ? 1.f / remaining : 0.f;
  }

  void run(int32_t* stereo, int frames) {
    Bank& bank = banks[current];
    // Keep the sample-accurate crossfade, including a fade ending mid-buffer.
    for (; frames > 0 && remaining; --frames, stereo += 2) {
      float l = stereo[0], r = stereo[1];
      float oldL = l, oldR = r;
      banks[1 - current].run(oldL, oldR);
      bank.run(l, r);
      const float fade = --remaining * step;
      stereo[0] = saturate(l + (oldL - l) * fade);
      stereo[1] = saturate(r + (oldR - r) * fade);
    }
    if (bank.flat()) return; // exact, bit-for-bit bypass
    while (frames > 0) {
      const int n = frames < BlockFrames ? frames : BlockFrames;
      for (int i = 0; i < n * 2; ++i) block[i] = stereo[i] * bank.preamp();
      bank.filterBlock(block, n);
      for (int i = 0; i < n * 2; ++i) stereo[i] = saturate(block[i]);
      stereo += n * 2;
      frames -= n;
    }
  }

private:
  static inline int32_t saturate(float value) {
    // INT32_MAX rounds up to 2^31 in float, outside the conversion range.
    if (value >= 2147483648.f) return INT32_MAX;
    if (value <= -2147483648.f) return INT32_MIN;
    return static_cast<int32_t>(value);
  }
  // Fixed processor-owned scratch, no allocation on the decoder stack.
  static constexpr int BlockFrames = 32;
  float block[BlockFrames * 2];
  Bank banks[2]{};
  int current = 0, remaining = 0;
  float step = 0.f;
  bool enabled = false;
};
}
