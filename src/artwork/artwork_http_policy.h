#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string_view>

namespace ArtworkHttpPolicy {
constexpr size_t MAX_METADATA_BYTES = 256 * 1024;

// MusicBrainz sends Retry-After as decimal seconds. Ignore malformed values
// and dates (the radio can boot without a wall clock). Limit the timer to a day.
constexpr uint32_t retryAfterMs(std::string_view header) {
  uint32_t seconds = 0;
  for (char c : header) {
    if (c < '0' || c > '9') return 0;
    if (seconds < 86400) seconds = seconds * 10 + (c - '0');
  }
  return (seconds > 86400 ? 86400 : seconds) * 1000U;
}

// Content-Length counts payload bytes. Chunked framing must still be consumed
// by HTTPClient, even if a nonconforming server also sends Content-Length.
class BodyBoundary {
public:
  constexpr void begin(int length, bool chunked) {
    bounded_ = length > 0 && !chunked;
    remaining_ = bounded_ ? static_cast<size_t>(length) : 0;
  }
  constexpr bool consume(size_t bytes) {
    if (!bounded_ || !bytes || !remaining_) return false;
    if (bytes >= remaining_) { remaining_ = 0; return true; }
    remaining_ -= bytes;
    return false;
  }
private:
  size_t remaining_ = 0;
  bool bounded_ = false;
};
} // namespace ArtworkHttpPolicy
