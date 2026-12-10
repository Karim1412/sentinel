#pragma once
#include <ArduinoJson.h>
#include <cmath>
#include <cstring>
#include "signal_processing.h"

namespace raqib {
struct Reading {
  double humidity = NAN;      // raw soil ADC, not VWC or air humidity
  double raindrop = NAN;      // raw plate ADC, not mm/h
  double waterLevel = NAN;    // filtered sensor-to-surface DISTANCE in cm
  double rainSound = NAN;     // one-second DC-removed RMS dBFS
  uint64_t sampleMs = 0;
};
inline void boundedNumber(JsonDocument& doc, const char* name,
                          double value, double lo, double hi, bool integer = false) {
  if (!std::isfinite(value) || value < lo || value > hi ||
      (integer && std::floor(value) != value)) doc[name] = nullptr;
  else doc[name] = integer ? value : roundOne(value);
}
inline size_t encode(const Reading& r, const char* boot, uint32_t seq,
                     uint64_t sentMs, bool metadata, char* output, size_t capacity) {
  if (capacity < 2 || sentMs < r.sampleMs || sentMs - r.sampleMs > 2000) return 0;
  StaticJsonDocument<512> doc;
  boundedNumber(doc, "humidity", r.humidity, 0, 4095, true);
  boundedNumber(doc, "raindrop", r.raindrop, 0, 4095, true);
  boundedNumber(doc, "water_level", r.waterLevel, MIN_DISTANCE_CM, MAX_DISTANCE_CM);
  boundedNumber(doc, "rain_sound", r.rainSound, -120, 0);
  if (metadata) {
    if (!boot || std::strlen(boot) != 16) return 0;
    for (const char* p = boot; *p; ++p)
      if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'))) return 0;
    doc["src"] = "raqib";
    doc["boot"] = boot;
    doc["seq"] = seq;
    doc["ms"] = r.sampleMs;
    doc["age_ms"] = sentMs - r.sampleMs;
  }
  const size_t length = measureJson(doc);
  if (doc.overflowed() || length > 255 || length >= capacity) return 0;
  return serializeJson(doc, output, capacity);
}
}
