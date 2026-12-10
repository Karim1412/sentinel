#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include "telemetry.h"
#include "input.h"
#include "snapshot.h"

oued::Settings settings() {
  oued::Settings c;
  c.soil = c.rain = oued::Unit::Adc;
  c.water = oued::Unit::DistanceCm;
  c.sound = oued::Unit::Dbfs;
  c.datum = 100;
  c.warning = 20; c.high = 40; c.urgent = 60; c.overflow = 80;
  return c;
}

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string mode = argv[1];
  if (mode == "wire") {
    const auto c = settings();
    raqib::Reading r;
    r.humidity = 1975; r.raindrop = 789; r.waterLevel = 67.5;
    r.rainSound = -32.8; r.sampleMs = 10000;
    char payload[256];
    auto n = raqib::encode(r, "0123456789abcdef", 1, 10005, true, payload, sizeof(payload));
    assert(n && n <= 255 && std::strlen(payload) == n);
    oued::Sample sample; const char* error = nullptr;
    assert(oued::parseSample(payload, n, c, sample, error));
    oued::SourceGuard guard; bool reset = false;
    assert(guard.accept(sample, false, reset));
    assert(!guard.accept(sample, false, reset)); // replay rejected
    oued::Engine engine(c);
    engine.ingest(sample, 10010, true);
    assert(std::fabs(engine.water(10010).level - 32.5) < 0.001);
    assert(std::isnan(engine.water(10010).eta)); // no invented forecast from one reading
    r.sampleMs += 10000;
    n = raqib::encode(r, "0123456789abcdef", 2, 20005, true, payload, sizeof(payload));
    assert(oued::parseSample(payload, n, c, sample, error));
    assert(guard.accept(sample, false, reset) && !reset);
    n = raqib::encode(r, "fedcba9876543210", 1, 20005, true, payload, sizeof(payload));
    assert(oued::parseSample(payload, n, c, sample, error));
    assert(guard.accept(sample, false, reset) && reset);
    r.humidity = NAN; r.raindrop = INFINITY; r.waterLevel = NAN; r.rainSound = NAN;
    n = raqib::encode(r, "fedcba9876543210", 2, 20005, true, payload, sizeof(payload));
    assert(oued::parseSample(payload, n, c, sample, error));
    engine.ingest(sample, 20010);
    assert(std::isnan(engine.water(20010).level));
    assert(engine.evaluate(20010).effective != oued::OVERFLOW);
    assert(std::strstr(payload, "\"water_level\":null"));
    assert(!std::strstr(payload, "NaN") && !std::strstr(payload, "Infinity"));
    assert(!raqib::encode(r, "bad", 3, 20010, true, payload, sizeof(payload)));
    assert(!raqib::encode(r, "0123456789abcdef", 3, 19000, true, payload, sizeof(payload)));
    assert(!raqib::encode(r, "0123456789abcdef", 3, 23001, true, payload, sizeof(payload)));
    assert(!raqib::encode(r, "0123456789abcdef", 3, 20010, true, payload, 20));
    r.humidity = 4095; r.raindrop = 4095; r.waterLevel = 400;
    r.rainSound = -120; r.sampleMs = 9007199254740000ULL;
    n = raqib::encode(r, "fedcba9876543210", UINT32_MAX, r.sampleMs + 1000, true, payload, sizeof(payload));
    assert(n && n <= 255 && oued::parseSample(payload, n, c, sample, error));
    n = raqib::encode(r, "ignored", 0, r.sampleMs, false, payload, sizeof(payload));
    sample = {};
    assert(oued::parseSample(payload, n, c, sample, error) && !sample.sequenced);
    r.waterLevel = 400.04; r.rainSound = 0.04; r.humidity = -1;
    n = raqib::encode(r, "", 0, r.sampleMs, false, payload, sizeof(payload));
    assert(std::strstr(payload, "\"water_level\":null"));
    assert(std::strstr(payload, "\"rain_sound\":null"));
    assert(std::strstr(payload, "\"humidity\":null"));
  } else if (mode == "echo") {
    raqib::EchoFilter filter;
    assert(std::isnan(filter.distance(1000)));
    filter.addPulse(5820, 1000); filter.addPulse(5821, 1110);
    assert(std::isnan(filter.distance(1110)));
    filter.addPulse(5819, 1220);
    assert(std::fabs(filter.distance(1220) - 100) < 0.1);
    assert(std::isnan(filter.distance(2300))); // old echo
    filter.addPulse(0, 2400); // no echo clears history
    assert(std::isnan(filter.distance(2400)));
    filter.addPulse(5820, 2510);
    assert(std::isnan(filter.distance(2510)));
    filter.addPulse(5820, 2620); filter.addPulse(5820, 2730);
    assert(std::isfinite(filter.distance(2730)));
    filter.addPulse(11640, 2840); // abrupt isolated outlier
    assert(std::isnan(filter.distance(2840)));
    filter.addPulse(30000, 2950); // outside physical range
    assert(std::isnan(filter.distance(2950)));
    filter.addPulse(20, 3060);
    assert(std::isnan(filter.distance(3060)));
  } else if (mode == "audio") {
    raqib::AudioWindow w;
    for (int i = 0; i < 16000; ++i) {
      const double v = 0.25 + 0.1 * std::sin(2 * 3.141592653589793 * 1000 * i / 16000);
      const int32_t s24 = int32_t(std::round(v * 8388608));
      w.add(s24 * 256); // positive signal with a DC offset
    }
    assert(std::fabs(w.dbfs() - (-23.0)) < 0.11);
    w.reset(); for (int i = 0; i < 16000; ++i) w.add(0);
    assert(std::isnan(w.dbfs()));
    w.reset(); for (int i = 0; i < 16000; ++i) w.add(123456 * 256);
    assert(std::isnan(w.dbfs())); // stuck constant signal is invalid
    w.reset(); for (int i = 0; i < 16000; ++i) w.add(i % 2 ? INT32_MAX : INT32_MIN);
    assert(std::isnan(w.dbfs())); // clipping invalid
    w.reset(); for (int i = 0; i < 200; ++i) w.add(i * 256);
    assert(std::isnan(w.dbfs())); // partial window
  } else if (mode == "trend") {
    const auto c = settings();
    oued::Engine engine(c); oued::SourceGuard guard;
    uint64_t t = 1000;
    for (uint32_t i = 0; i <= 12; ++i) {
      raqib::Reading r;
      r.humidity = 2300; r.raindrop = 1000; r.rainSound = -30;
      r.waterLevel = 90 - double(i); r.sampleMs = t;
      char payload[256];
      auto n = raqib::encode(r, "0123456789abcdef", i + 1, t + 3, true, payload, sizeof(payload));
      oued::Sample s; const char* error = nullptr; bool reset = false;
      assert(oued::parseSample(payload, n, c, s, error) && guard.accept(s, false, reset));
      engine.ingest(s, t + 5, reset);
      t += 10000;
    }
    auto water = engine.water(t - 9995);
    assert(std::fabs(water.level - 22) < 0.001);
    assert(std::fabs(water.rate - 6) < 0.001);
    assert(std::fabs(water.eta - 58.0 / 6) < 0.001);
    auto missing = settings(); missing.datum = NAN;
    oued::Engine noDatum(missing);
    auto s = engine.sample(); noDatum.ingest(s, t);
    assert(std::isnan(noDatum.water(t).level));
    assert(std::isnan(engine.water(t + 90000).level)); // stale data cleared
    StaticJsonDocument<6144> report;
    oued::LinkInfo link; oued::HarisInfo haris;
    link.radioReady = true; link.accepted = 13;
    oued::snapshot(report, engine, t - 9995, c, link, haris, "test", 1, false,
                   "adc", "adc", "distance_cm", "dbfs");
    serializeJson(report, std::cout);
  } else if (mode == "airtime") {
    assert(raqib::transmissionGapMs(100000, 10000, 1.0) >= 10000);
    assert(raqib::transmissionGapMs(200000, 10000, 1.0) >= 20000);
    assert(raqib::transmissionGapMs(1000, 10000, 0) == UINT64_MAX);
  } else return 2;
  std::cout << "\nPASS " << mode << "\n";
}
