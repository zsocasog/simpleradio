#pragma once
#include <ArduinoJson.h>
#include "../audio/eq_settings.h"

namespace GraphicEq {
inline bool readBands(JsonVariantConst input, Bands& bands) {
  if (!input.is<JsonArrayConst>() || input.size() != BandCount) return false;
  Bands checked{};
  for (int i = 0; i < BandCount; ++i) {
    if (!input[i].is<int>()) return false;
    const int value = input[i].as<int>();
    if (value < -LimitDb || value > LimitDb) return false;
    checked[i] = value;
  }
  bands = checked;
  return true;
}

inline void writeBands(JsonDocument& doc, const Bands& bands) {
  auto values = doc["eqBands"].to<JsonArray>();
  for (int8_t value : bands) values.add(value);
}
}
