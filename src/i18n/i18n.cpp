#include "i18n.h"
#include <LittleFS.h>
#include <atomic>
#include <cstring>

namespace {
using I18n::Pack;
#include "radio_language_packs.inc"
constexpr size_t packCount = sizeof(packs) / sizeof(packs[0]);
bool available[packCount]{};
std::atomic<const Pack*> selected{&packs[defaultIndex]};
}

namespace I18n {
void begin(const char* savedCode) {
  for (size_t i = 0; i < packCount; ++i) available[i] = LittleFS.exists(packs[i].webPath);
  const Pack* initial = find(savedCode);
  if (!initial) initial = installed(defaultIndex);
  for (size_t i = 0; !initial && i < packCount; ++i) initial = installed(i);
  select(initial ? *initial : packs[defaultIndex]);
}

size_t count() { return packCount; }
const Pack* installed(size_t i) { return i < packCount && available[i] ? &packs[i] : nullptr; }
const Pack* find(const char* code) {
  for (size_t i = 0; code && i < packCount; ++i) {
    if (available[i] && std::strcmp(packs[i].strings.LANGUAGE_CODE, code) == 0) return &packs[i];
  }
  return nullptr;
}
const Pack& active() { return *selected.load(); }
void select(const Pack& pack) { selected.store(&pack); }
const char* dictionaryPath() {
  const Pack& pack = active();
  return available[&pack - packs] ? pack.webPath : "/i18n.js";
}
}
