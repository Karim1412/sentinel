#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace raqib {
constexpr double MIN_DISTANCE_CM = 2.0;
constexpr double MAX_DISTANCE_CM = 400.0;

inline double roundOne(double v) {
  return std::isfinite(v) ? std::round(v * 10.0) / 10.0 : NAN;
}

// Median of recent consecutive valid echoes. A no-echo event immediately
// invalidates the estimate; old good echoes cannot hide a disconnected sensor.
class EchoFilter {
  double values[5] = {};
  unsigned count = 0, slot = 0;
  uint64_t lastMs = 0;
 public:
  void reset() { count = slot = 0; lastMs = 0; }
  void addPulse(uint32_t pulseUs, uint64_t now) {
    const double cm = pulseUs / 58.2;
    if (pulseUs == 0 || cm < MIN_DISTANCE_CM || cm > MAX_DISTANCE_CM ||
        (count && (now < lastMs || now - lastMs > 1000))) {
      reset();
      if (pulseUs == 0 || cm < MIN_DISTANCE_CM || cm > MAX_DISTANCE_CM) return;
    }
    values[slot] = cm;
    slot = (slot + 1) % 5;
    if (count < 5) ++count;
    lastMs = now;
  }
  double distance(uint64_t now) const {
    if (count < 3 || now < lastMs || now - lastMs > 1000) return NAN;
    double sorted[5];
    std::copy(values, values + count, sorted);
    std::sort(sorted, sorted + count);
    if (sorted[count - 1] - sorted[0] > 1.5) return NAN;
    return roundOne(sorted[count / 2]);
  }
  unsigned samples() const { return count; }
};

// Welford variance removes DC before converting the INMP441's signed,
// left-aligned 24-bit signal to RMS dBFS. This is not sound-pressure dB SPL.
class AudioWindow {
  size_t n = 0, clipped = 0;
  double mean = 0, m2 = 0;
 public:
  void reset() { n = clipped = 0; mean = m2 = 0; }
  void add(int32_t word) {
    const int32_t s24 = word >> 8;
    const double v = s24 / 8388608.0;
    if (std::fabs(v) >= 0.98) ++clipped;
    ++n;
    const double delta = v - mean;
    mean += delta / n;
    m2 += delta * (v - mean);
  }
  size_t size() const { return n; }
  double dbfs() const {
    if (n < 16000 || double(clipped) / n >= 0.01) return NAN;
    const double rms = std::sqrt(std::max(0.0, m2 / n));
    // A constant/zero buffer is a capture fault, not evidence of no rain.
    if (!std::isfinite(rms) || rms <= 1.0 / 8388608.0 || rms > 1.0) return NAN;
    const double result = 20.0 * std::log10(rms);
    return result >= -120.0 && result <= 0.0 ? roundOne(result) : NAN;
  }
};

inline uint64_t transmissionGapMs(uint64_t airtimeUs, unsigned configuredMs,
                                 double airtimePercent) {
  if (!std::isfinite(airtimePercent) || airtimePercent <= 0 || airtimePercent > 100)
    return UINT64_MAX;
  const auto cap = uint64_t(std::ceil(airtimeUs / (10.0 * airtimePercent))) + 20;
  return std::max(uint64_t(configuredMs), cap);
}
}
