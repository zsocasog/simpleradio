#include "../../src/audio/stream_retry.h"

constexpr bool capped() {
  StreamRetry r;
  uint32_t t = UINT32_MAX - 1000;
  r.begin(t, 0);
  r.failed();
  if (!r.exhausted(false) || r.exhausted(true)) return false;
  for (int i = 1; i <= 5; ++i) {
    if (r.due(t + 4999, t, 5000) || !r.due(t + 5000, t, 5000)) return false;
    t += 5000;
    r.begin(t, 0);
    if (r.attempts != i || r.observe(t, 0) || r.stalled(t + 24999) || !r.stalled(t + 25000)) return false;
    // Brief audio followed by a disconnect must not give five new attempts.
    if (!r.observe(t + 1, 1) || r.observe(t + 10, 2) || !r.stalled(t + 15010)) return false;
    r.failed();
    if (r.exhausted(true) != (i == 5)) return false;
  }
  return !r.due(t + 50000, t, 5000);
}
constexpr bool recovered() {
  StreamRetry r;
  r.begin(0, 0);
  r.failed();
  r.begin(100, 1);
  r.observe(200, 2);
  r.observe(5400, 3);
  if (!r.attempts) return false; // progress was interrupted
  for (int i = 1; i <= 5; ++i) r.observe(5400 + i * 1000, 3 + i);
  if (r.attempts || r.stalled(10401)) return false;
  r.failed();
  return !r.exhausted(true) && r.due(12000, 11000, 1000);
}
static_assert(capped());
static_assert(recovered());
