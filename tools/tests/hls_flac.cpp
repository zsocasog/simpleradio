#include "../../src/audio/hls_flac.h"
using namespace SimpleRadioFlac;

constexpr bool formatCheck() {
  // Minimal stsd with one 48 kHz, stereo, 16-bit STREAMINFO block.
  uint8_t bytes[142] = {};
  const char* names[] = {"moov", "trak", "mdia", "minf", "stbl", "stsd", "fLaC", "dfLa"};
  const int offsets[] = {0, 8, 16, 24, 32, 40, 56, 92};
  for (int i = 0; i < 8; ++i) {
    bytes[offsets[i] + 3] = sizeof(bytes) - offsets[i];
    for (int j = 0; j < 4; ++j) bytes[offsets[i] + 4 + j] = names[i][j];
  }
  bytes[55] = 1;
  bytes[104] = 0x80;
  bytes[107] = 34;
  bytes[118] = 0x0b;
  bytes[119] = 0xb8;
  bytes[120] = 2;
  bytes[121] = 0xf0;
  Format f;
  if (!f.parse({bytes, sizeof(bytes)}) || f.rate != 48000 || f.channels != 2 || f.bits != 16) return false;
  for (size_t n = 0; n < sizeof(bytes); ++n) if (f.parse({bytes, n})) return false;
  bytes[60] = 'a';
  return !f.parse({bytes, sizeof(bytes)});
}

constexpr bool demuxCheck() {
  constexpr uint8_t segment[] = {
    0,0,0,10,'e','m','s','g',4,7,
    0,0,0,10,'m','o','o','f',5,9,
    0,0,0,12,'m','d','a','t',0xff,0xf8,0xca,0x18
  };
  for (size_t chunk = 1; chunk <= sizeof(segment); ++chunk) {
    Fragment f;
    uint8_t event[2]{}, buf[sizeof(segment)]{};
    size_t total = 0;
    for (size_t offset = 0; offset < sizeof(segment); offset += chunk) {
      size_t len = sizeof(segment) - offset, out = 0;
      if (len > chunk) len = chunk;
      for (size_t j = 0; j < len; ++j) buf[j] = segment[offset + j];
      if (!f.consume(buf, len, out, event) || out > len) return false;
      for (size_t j = 0; j < out; ++j) if (buf[j] != segment[28 + total++]) return false;
      if (offset + len < sizeof(segment) && f.complete()) return false;
    }
    if (!f.complete() || total != 4 || event[0] != 4 || event[1] != 7) return false;
  }
  size_t out = 0;
  uint8_t bad[] = {0,0,0,9,'m','d','a','t',0};
  if (Fragment{}.consume(bad, sizeof(bad), out)) return false;
  bad[3] = 1;
  return !Fragment{}.consume(bad, sizeof(bad), out);
}

constexpr bool titleCheck() {
  uint8_t emsg[] = {0,0,'I','D','3',4,0,0,0,0,0,24,
                    'T','P','E','1',0,0,0,2,0,0,3,'A',
                    'T','I','T','2',0,0,0,2,0,0,3,'B'};
  Title t;
  if (!t.parse(emsg, sizeof(emsg)) || t.artist[0] != 'A' || t.title[0] != 'B') return false;
  emsg[28] = 0xff;
  return !Title{}.parse(emsg, sizeof(emsg));
}

static_assert(formatCheck());
static_assert(demuxCheck());
static_assert(titleCheck());
