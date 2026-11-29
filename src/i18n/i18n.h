#pragma once

#include <stddef.h>
#include "radio_language_strings.h"

namespace I18n {
struct Pack {
  const char* webPath;
  Language strings;
};
void begin(const char* savedCode);
size_t count();
const Pack* installed(size_t index);
const Pack* find(const char* code);
const Pack& active();
void select(const Pack& pack);
const char* dictionaryPath();
inline const Language& current() { return active().strings; }
}
