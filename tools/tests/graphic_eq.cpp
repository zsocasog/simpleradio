// Host signal tests. Build with a C++17 compiler and run the resulting file.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "../../src/audio/graphic_eq.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

using namespace GraphicEq;

static float measure(const Bands& bands, int rate, double hz) {
  Bank bank;
  bank.prepare(bands, rate);
  double energy = 0, original = 0;
  for (int i = 0; i < rate; ++i) {
    const float sample = float(0.1 * sin(6.28318530718 * hz * i / rate));
    float l = sample, r = 0;
    bank.run(l, r);
    assert(r == 0 && isfinite(l));
    if (i > rate / 2) {
      energy += l * l;
      original += sample * sample;
    }
  }
  return 10.f * log10f(float(energy / original)) - 20.f * log10f(bank.preamp());
}

// Compare the block path against the original sample-by-sample cascade,
// including tails across calls, asymmetric channels and a mid-buffer fade.
static void checkBlocks() {
  auto clip = [](float x) {
    return x >= 2147483648.f ? INT32_MAX : x <= -2147483648.f ? INT32_MIN : int32_t(x);
  };
  Settings first, second;
  first.gains = {-3, 5, 0, 7, -4, 1, 0, 3, 2, -2};
  second.gains = {1, 0, -6, 6, 0, 2, -1, 4, -5, 7};
  for (int rate : {22050, 44100, 48000}) {
    Processor processor;
    Bank before, after;
    before.prepare(first.gains, rate);
    after.prepare(second.gains, rate);
    processor.update(first, rate, true);
    unsigned seed = 42;
    int fade = 0;
    bool switched = false;
    const float step = 1.f / (rate / 100);
    for (int frames : {0, 1, 31, 32, 33, 127, 2048, 17, 1, 1024, 63}) {
      if (frames == 127) {
        processor.update(second, rate, false);
        switched = true;
        fade = rate / 100;
      }
      int32_t pcm[4098], reference[4098];
      for (int i = 0; i < frames * 2 + 2; ++i) {
        seed = 1664525u * seed + 1013904223u;
        pcm[i] = reference[i] = int32_t(seed);
      }
      for (int i = 0; i < frames * 2; i += 2) {
        float l = reference[i], r = reference[i + 1];
        if (fade > 0) {
          float oldL = l, oldR = r;
          before.run(oldL, oldR);
          after.run(l, r);
          const float t = --fade * step;
          l += (oldL - l) * t;
          r += (oldR - r) * t;
        } else if (!switched) {
          before.run(l, r);
        } else {
          after.run(l, r);
        }
        reference[i] = clip(l);
        reference[i + 1] = clip(r);
      }
      processor.run(pcm, frames);
      assert(!memcmp(pcm, reference, (frames * 2 + 2) * sizeof(int32_t)));
    }
  }
}

int main() {
  checkBlocks();
  float worst = 0;
  int tested = 0;
  for (int rate : {8000, 16000, 22050, 32000, 44100, 48000, 96000}) {
    for (int band = 0; band < BandCount; ++band) {
      const double center = 31.25 * (1 << band);
      for (int gain : {-12, -3, 6, 12}) {
        Bands curve{};
        curve[band] = gain;
        if (center * 2 >= rate) {
          Bank bank;
          bank.prepare(curve, rate);
          assert(bank.flat() && bank.preamp() == 1.f);
          continue;
        }
        const float db = measure(curve, rate, center);
        const float error = fabsf(db - gain);
        if (error > worst) worst = error;
        if (error > .4f) {
          printf("Tone failed %d Hz / %.2f Hz: wanted %d got %.3f dB\n", rate, center, gain, db);
          return 1;
        }
        assert(fabsf(measure(curve, rate, center > 1000 ? 125 : 3000)) < 1.f);
        ++tested;
      }
    }
  }
  printf("%d center measurements; worst error %.3f dB\n", tested, worst);
  Settings eq;
  Processor processor;
  int32_t pcm[] = {INT32_MIN, INT32_MAX, 42, -55, 16900323, 0}, copy[6];
  memcpy(copy, pcm, sizeof(pcm));
  processor.update(eq, 48000, true);
  processor.run(pcm, 3);
  assert(!memcmp(pcm, copy, sizeof(pcm)));
  eq.gains.fill(12);
  for (int rate : {32000, 44100, 48000}) {
    Bank full;
    full.prepare(eq.gains, rate);
    float peak = 0;
    for (int i = 0; i < rate * 3; ++i) {
      float left = float(.99 * sin(6.28318530718 * 20 * (exp(2.30 * i / rate) - 1) / 2.30));
      float right = -left;
      full.run(left, right);
      assert(left == -right && isfinite(left));
      peak = fmaxf(peak, fabsf(left));
    }
    printf("Full boost sweep at %d Hz: peak %.4f, trim %.2f dB\n", rate, peak, 20 * log10f(full.preamp()));
    assert(peak < 1.f);
  }
  processor.update(eq, 48000, false);
  for (int i = 0; i < 4096; ++i) {
    int32_t frame[] = {i % 3 ? INT32_MAX : INT32_MIN, 0};
    processor.run(frame, 1);
    assert(frame[1] == 0);
  }
  processor.update(eq, 44100, true);
  int32_t silence[4]{};
  processor.run(silence, 2);
  for (const int32_t sample : silence) assert(sample == 0);
  eq.enabled = false;
  processor.update(eq, 44100, false);
  processor.run(pcm, 3);
  assert(!memcmp(pcm, copy, sizeof(pcm)));
  return 0;
}
