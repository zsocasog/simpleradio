#pragma once
#include <stddef.h>
#include <stdint.h>

// Audio-only, unencrypted FLAC fragments. Parse the initialization segment
// once. Never allocate a whole media segment or send MP4 headers to FLAC.
namespace SimpleRadioFlac {
constexpr size_t MAX_INIT = 8192;
constexpr size_t MAX_TAG = 2048;

constexpr uint32_t be32(const uint8_t* p) {
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
constexpr bool isType(const uint8_t* p, const char* type) {
  return p[0] == type[0] && p[1] == type[1] && p[2] == type[2] && p[3] == type[3];
}

struct Box {
  const uint8_t* data = nullptr;
  size_t size = 0;

  // Return a unique direct child. Reject multiple tracks/sample descriptions.
  constexpr Box child(const char* type, size_t offset = 0) const {
    Box result{};
    while (offset < size) {
      if (size - offset < 8) return {};
      const uint32_t len = be32(data + offset);
      if (len < 8 || len > size - offset) return {};
      if (isType(data + offset + 4, type)) {
        if (result.data) return {};
        result = {data + offset + 8, len - 8};
      }
      offset += len;
    }
    return result;
  }
};

struct Format {
  uint32_t rate = 0;
  uint8_t channels = 0;
  uint8_t bits = 0;

  constexpr bool parse(Box init) {
    if (!init.data || init.size > MAX_INIT) return false;
    const auto stsd = init.child("moov").child("trak").child("mdia")
                          .child("minf").child("stbl").child("stsd");
    if (stsd.size < 8 || be32(stsd.data + 4) != 1) return false;
    const auto dfla = stsd.child("fLaC", 8).child("dfLa", 28);
    if (dfla.size < 42 || be32(dfla.data) != 0 ||
        (be32(dfla.data + 4) & 0x7fffffffU) != 34) return false;
    const auto* si = dfla.data + 8; // STREAMINFO
    rate = be32(si + 10) >> 12;
    channels = ((si[12] >> 1) & 7) + 1;
    bits = (((si[12] & 1) << 4) | (si[13] >> 4)) + 1;
    return rate >= 8000 && rate <= 96000 && channels <= 2 && (bits == 16 || bits == 24);
  }
};

struct Fragment {
  uint8_t header[8]{};
  uint8_t used = 0;
  uint32_t remaining = 0;
  bool moof = false, media = false, audio = false, event = false;
  size_t tagBytes = 0;

  // The input can end in the middle of any header or payload. Output always
  // trails the read cursor, so the caller can use the decoder's ring buffer.
  constexpr bool consume(uint8_t* data, size_t len, size_t& out, uint8_t* tag = nullptr) {
    out = 0;
    for (size_t pos = 0; pos < len;) {
      if (!remaining) {
        header[used++] = data[pos++];
        if (used < 8) continue;
        used = 0;
        const auto size = be32(header);
        if (size < 8) return false;
        remaining = size - 8;
        if (isType(header + 4, "moof")) moof = true;
        audio = isType(header + 4, "mdat");
        event = tag && !tagBytes && isType(header + 4, "emsg") && remaining <= MAX_TAG;
        if (audio) {
          if (!moof || !remaining) return false;
          media = true;
        }
        continue;
      }
      const size_t count = remaining < len - pos ? remaining : len - pos;
      if (audio) {
        if (out != pos) {
          for (size_t i = 0; i < count; ++i) data[out + i] = data[pos + i];
        }
        out += count;
      } else if (event) {
        for (size_t i = 0; i < count; ++i) tag[tagBytes++] = data[pos + i];
      }
      pos += count;
      remaining -= count;
    }
    return true;
  }
  constexpr bool complete() const { return media && !used && !remaining; }
};

// Timed metadata is optional. Only accept plain UTF-8/ASCII ID3v2.4 text.
constexpr uint32_t syncSafe(const uint8_t* p) {
  if (be32(p) & 0x80808080U) return UINT32_MAX;
  return uint32_t(p[0]) << 21 | uint32_t(p[1]) << 14 | uint32_t(p[2]) << 7 | p[3];
}
struct Title {
  char artist[96]{};
  char title[128]{};
  constexpr bool parse(const uint8_t* p, size_t len) {
    while (len >= 10 && !isType(p, "ID3\4")) { ++p; --len; }
    if (len < 10 || p[5] || syncSafe(p + 6) > len - 10) return false;
    len = syncSafe(p + 6);
    p += 10;
    while (len >= 10 && p[0]) {
      size_t n = syncSafe(p + 4);
      if (!n || n > len - 10) return false;
      const bool performer = isType(p, "TPE1");
      if ((performer || isType(p, "TIT2")) && !p[9] && (p[10] == 3 || !p[10])) {
        char* dest = performer ? artist : title;
        size_t capacity = performer ? sizeof(artist) : sizeof(title);
        if (n <= capacity) {
          for (size_t i = 1; i < n; ++i) dest[i - 1] = char(p[10 + i]);
          dest[n - 1] = 0;
        }
      }
      p += 10 + n;
      len -= 10 + n;
    }
    return title[0] && artist[0];
  }
};

struct Stream {
  bool loading = false;
  bool ready = false;
  uint32_t received = 0;
  Fragment fragment{};
};
// The radio has one Audio instance. Only the pump task touches this state.
inline Stream stream{};
} // namespace SimpleRadioFlac
