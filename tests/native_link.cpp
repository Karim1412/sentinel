#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>
#include "telemetry.h"
#include "input.h"
#include "haris_protocol.h"
#include "haris_view.h"
#include "snapshot.h"

// Test keys only. Production keys are generated per installation by
// configure_link.py into git-ignored local_config.h files.
static const uint8_t KEY_RAQIB[16] = {0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11,0x11};
static const uint8_t KEY_HARRIS[16] = {0x22,0x22,0x22,0x22,0x22,0x22,0x22,0x22,0x22,0x22,0x22,0x22,0x22,0x22,0x22,0x22};

oued::Settings settings() {
  oued::Settings c;
  c.soil = c.rain = oued::Unit::Adc;
  c.water = oued::Unit::DistanceCm;
  c.sound = oued::Unit::Dbfs;
  c.datum = 100;
  c.warning = 20; c.high = 40; c.urgent = 60; c.overflow = 80;
  return c;
}

static std::vector<uint8_t> sealTelemetry(const oued_sec::Telemetry &t, uint32_t epoch, uint32_t counter,
                                          const uint8_t key[16] = KEY_RAQIB) {
  uint8_t plain[oued_sec::TELEMETRY_PAYLOAD];
  oued_sec::packTelemetry(t, plain);
  const oued_sec::Header h{oued_sec::NODE_RAQIB, oued_sec::MSG_TELEMETRY, epoch, counter};
  std::vector<uint8_t> frame(oued_sec::frameSizeFor(oued_sec::MSG_TELEMETRY));
  size_t n = 0;
  assert(oued_sec::seal(key, h, plain, sizeof(plain), frame.data(), frame.size(), n));
  assert(n == frame.size());
  return frame;
}

static oued_sec::Telemetry sampleTelemetry(uint64_t sampleMs, double water = 67.5) {
  oued_sec::Telemetry t;
  t.humidity = 1975; t.raindrop = 789; t.water = water; t.sound = -32.8;
  t.sampleMs = uint32_t(sampleMs); t.ageMs = 5;
  return t;
}

static void testWire() {
  const auto c = settings();
  oued::TelemetryReceiver receiver;
  oued::Sample s; bool reset = false, advanced = false, due = false;
  oued_sec::Header h;
  auto frame = sealTelemetry(sampleTelemetry(10000), 1, 1);
  assert(frame.size() == 35); // 11 header + 16 payload + 8 tag, vs ~90 B JSON
  assert(receiver.accept(frame.data(), frame.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::None);
  assert(s.humidity == 1975 && s.raindrop == 789 && std::fabs(s.water - 67.5) < 1e-9 &&
         std::fabs(s.sound + 32.8) < 1e-9 && s.sequenced && !s.tamper);
  oued::Engine engine(c);
  engine.ingest(s, 10010, reset);
  assert(std::fabs(engine.water(10010).level - 32.5) < 0.001);
  assert(std::isnan(engine.water(10010).eta));
  // Exact replay of the same sealed frame is rejected and cannot re-ingest.
  assert(receiver.accept(frame.data(), frame.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::Replay);
  // Forged/raised-counter frame still needs the key: flip a payload byte.
  auto forged = sealTelemetry(sampleTelemetry(20000), 1, 2);
  forged[15] ^= 0x01;
  assert(receiver.accept(forged.data(), forged.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::BadTag);
  // Same counter, different content: replay within the epoch.
  auto sameCounter = sealTelemetry(sampleTelemetry(20000), 1, 1);
  assert(receiver.accept(sameCounter.data(), sameCounter.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::Replay);
  // A new epoch resets the counter and resets engine history.
  auto rebooted = sealTelemetry(sampleTelemetry(30000), 2, 1);
  assert(receiver.accept(rebooted.data(), rebooted.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::None && reset && advanced);
  // An old epoch can never come back, even with a huge counter.
  auto oldEpoch = sealTelemetry(sampleTelemetry(40000), 1, 4000000000u);
  assert(receiver.accept(oldEpoch.data(), oldEpoch.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::StaleEpoch);
  // Plaintext JSON is not a frame type any more.
  const char *legacy = R"({"humidity":1975,"raindrop":789,"water_level":67.5,"rain_sound":-32.8,"src":"raqib","boot":"0123456789abcdef","seq":9,"ms":50000,"age_ms":4})";
  assert(receiver.accept(reinterpret_cast<const uint8_t *>(legacy), strlen(legacy), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) != oued_sec::Reject::None);
  // Missing sensors travel as sentinels and decode to NAN, never guesses.
  oued_sec::Telemetry empty; empty.humidity = NAN; empty.raindrop = NAN; empty.water = NAN; empty.sound = NAN;
  empty.sampleMs = 60000; empty.ageMs = 5; empty.flags = oued_sec::TELEMETRY_FLAG_TAMPER;
  auto nullFrame = sealTelemetry(empty, 2, 2);
  assert(receiver.accept(nullFrame.data(), nullFrame.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::None);
  assert(std::isnan(s.humidity) && std::isnan(s.water) && std::isnan(s.sound) && s.tamper);
  engine.ingest(s, 60010);
  assert(std::isnan(engine.water(60010).level));
  assert(engine.evaluate(60010).effective != oued::OVERFLOW);
  // Out-of-range encodings (authenticated but implausible) are dropped.
  uint8_t plain[oued_sec::TELEMETRY_PAYLOAD] = {0};
  oued_sec::put16le(plain + 0, 4096); // humidity above ADC range, not the sentinel
  const oued_sec::Header badHeader{oued_sec::NODE_RAQIB, oued_sec::MSG_TELEMETRY, 2, 3};
  uint8_t badFrame[35]; size_t badLen = 0;
  assert(oued_sec::seal(KEY_RAQIB, badHeader, plain, sizeof(plain), badFrame, sizeof(badFrame), badLen));
  assert(receiver.accept(badFrame, badLen, KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::Implausible);
  // Stale authenticated sample (age beyond the stale window) is dropped.
  // age_ms is a u16 on the wire, so exercise expiry with a 30 s window here;
  // in production the engine's fresh() window (receive time + age) applies
  // the configured 90 s stale bound on top of this check.
  oued_sec::Telemetry staleT = sampleTelemetry(70000); staleT.ageMs = 60000;
  auto stale = sealTelemetry(staleT, 2, 4);
  assert(receiver.accept(stale.data(), stale.size(), KEY_RAQIB, 30000, s, reset, advanced, due, h) == oued_sec::Reject::Expired);
  // The expired frame consumed its counter: resending it is a replay.
  assert(receiver.accept(stale.data(), stale.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::Replay);
  // Wrong pairwise key cannot forge Raqib telemetry (stolen-Harris case).
  auto wrongKey = sealTelemetry(sampleTelemetry(80000), 2, 5, KEY_HARRIS);
  assert(receiver.accept(wrongKey.data(), wrongKey.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::BadTag);
  // Gap accounting: counter jumps 4 -> 9, so counters 5..8 are counted missing.
  auto afterGap = sealTelemetry(sampleTelemetry(90000), 2, 9);
  assert(receiver.accept(afterGap.data(), afterGap.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::None);
  assert(receiver.missingPackets() == 4);
  // Persisted epoch survives a receiver reboot: old epochs stay rejected.
  oued::TelemetryReceiver rebootedRx;
  rebootedRx.restore(2, 0);
  auto oldAfterReboot = sealTelemetry(sampleTelemetry(90000), 1, 99);
  assert(rebootedRx.accept(oldAfterReboot.data(), oldAfterReboot.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::StaleEpoch);
}

static void testSecureFrames() {
  // Harris alert roundtrip with replay + tamper + cross-key rejection.
  oued_sec::ReplayGuard guard;
  haris::Message m;
  m.epoch = 5; m.counter = 1; m.status = oued::OVERFLOW; m.fresh = true;
  m.levelMm = 725; m.etaSec = 120; m.ttlMs = 90000; m.challenge = 0xC0FFEE;
  m.evidenceEpoch = 7; m.evidenceCounter = 99;
  uint8_t frame[64];
  size_t n = haris::encodeAlert(m, KEY_HARRIS, frame, sizeof(frame));
  assert(n == 47); // 11 header + 20 payload (incl. evidence echo) + 16 tag
  haris::Message decoded;
  assert(haris::decodeAlert(frame, n, KEY_HARRIS, guard, decoded) == oued_sec::Reject::None);
  assert(decoded.status == oued::OVERFLOW && decoded.levelMm == 725 && decoded.etaSec == 120 &&
         decoded.ttlMs == 90000 && decoded.challenge == 0xC0FFEE &&
         decoded.evidenceEpoch == 7 && decoded.evidenceCounter == 99);
  assert(haris::decodeAlert(frame, n, KEY_HARRIS, guard, decoded) == oued_sec::Reject::Replay);
  oued_sec::ReplayGuard guard2;
  assert(haris::decodeAlert(frame, n, KEY_RAQIB, guard2, decoded) == oued_sec::Reject::BadTag); // wrong pairwise key
  frame[20] ^= 0x02;
  oued_sec::ReplayGuard guard3;
  assert(haris::decodeAlert(frame, n, KEY_HARRIS, guard3, decoded) == oued_sec::Reject::BadTag);
  // Hello + Ack roundtrips on their own guards/counters.
  oued_sec::ReplayGuard harrisGuard;
  uint8_t hello[64];
  const uint32_t fp = oued_sec::helloFingerprint(KEY_HARRIS, "test-config");
  size_t hn = haris::encodeHello(0xC0FFEE, KEY_HARRIS, 3, 1, fp, hello, sizeof(hello));
  assert(hn == 27);
  uint32_t challenge = 0;
  assert(haris::decodeHello(hello, hn, KEY_HARRIS, harrisGuard, challenge, nullptr, nullptr, fp) == oued_sec::Reject::None && challenge == 0xC0FFEE);
  { // Same key, wrong configuration generation: fingerprint mismatch rejected.
    oued_sec::ReplayGuard g;
    assert(haris::decodeHello(hello, hn, KEY_HARRIS, g, challenge, nullptr, nullptr, fp ^ 0xFFu) == oued_sec::Reject::Implausible);
  }
  { // SHA-256 reference vectors + fingerprint stability (cross-checked vs OpenSSL).
    uint8_t digest[32];
    oued_sec::sha256(reinterpret_cast<const uint8_t *>("abc"), 3, digest);
    const uint8_t expectAbc[32] = {0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
                                   0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
    assert(!memcmp(digest, expectAbc, 32));
    uint8_t seqKey[16];
    for (int i = 0; i < 16; ++i) seqKey[i] = uint8_t(i);
    assert(oued_sec::keyFingerprint(seqKey) == 0x26cb45beu);
    assert(oued_sec::helloFingerprint(seqKey, "0123456789abcdef") == 0x35bf3f6au);
  }
  assert(haris::decodeHello(hello, hn, KEY_HARRIS, harrisGuard, challenge) == oued_sec::Reject::Replay);
  haris::Ack ack{5, 1, true, false};
  uint8_t ackFrame[64];
  size_t an = haris::encodeAck(ack, KEY_HARRIS, 3, 2, ackFrame, sizeof(ackFrame));
  assert(an == 39);
  haris::Ack decodedAck;
  assert(haris::decodeAck(ackFrame, an, KEY_HARRIS, harrisGuard, decodedAck) == oued_sec::Reject::None);
  assert(decodedAck.ackedEpoch == 5 && decodedAck.ackedCounter == 1 && decodedAck.displayed && !decodedAck.played);
  // Screen policy: fresh shows RX age, tamper wins, expiry shows WARNING LINK LOST.
  haris::Message live; live.status = oued::WARNING; live.fresh = true; live.ttlMs = 90000; live.levelMm = 500;
  auto view = haris::screenView(true, live, 1000, 4000, true);
  assert(std::string(view.heading).find("RX") != std::string::npos);
  live.tamper = true;
  view = haris::screenView(true, live, 1000, 4000, true);
  assert(std::string(view.heading) == "TAMPER WARNING");
  live.tamper = false;
  view = haris::screenView(true, live, 1000, 200000, true);
  assert(std::string(view.heading) == "WARNING LINK LOST");
  view = haris::screenView(false, live, 0, 4000, true);
  assert(std::string(view.heading) == "HARRIS: WAITING");
  // Status enum mirrors the wire constants.
  static_assert(oued_sec::STATUS_OVERFLOW == oued::OVERFLOW, "status mirror drift");
  static_assert(oued_sec::STATUS_UNKNOWN == oued::UNKNOWN, "status mirror drift");
}

static void printVector() {
  uint8_t key[16];
  for (int i = 0; i < 16; ++i) key[i] = uint8_t(i);
  uint8_t plain[16];
  for (int i = 0; i < 16; ++i) plain[i] = uint8_t(i);
  const oued_sec::Header h{oued_sec::NODE_RAQIB, oued_sec::MSG_TELEMETRY, 0x11223344, 0x55667788};
  uint8_t nonce[oued_sec::NONCE_SIZE];
  oued_sec::buildNonce(h, nonce);
  uint8_t frame[35]; size_t n = 0;
  assert(oued_sec::seal(key, h, plain, sizeof(plain), frame, sizeof(frame), n));
  auto hex = [](const uint8_t *p, size_t len) {
    std::string out;
    char buf[3];
    for (size_t i = 0; i < len; ++i) { snprintf(buf, sizeof(buf), "%02x", p[i]); out += buf; }
    return out;
  };
  printf("NONCE=%s\n", hex(nonce, sizeof(nonce)).c_str());
  printf("CT=%s\n", hex(frame + 11, 16).c_str());
  printf("TAG=%s\n", hex(frame + 27, 8).c_str());
  printf("FRAME=%s\n", hex(frame, n).c_str());
}

int main(int argc, char** argv) {
  assert(argc == 2);
  const std::string mode = argv[1];
  if (mode == "wire") {
    testWire();
  } else if (mode == "secure") {
    testSecureFrames();
  } else if (mode == "vector") {
    printVector(); std::cout << "PASS vector\n"; return 0;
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
    w.reset(); for (int i = 0; i < 200; ++i) w.add(i % 2 ? INT32_MAX : INT32_MIN);
    assert(std::isnan(w.dbfs())); // clipping invalid
    w.reset(); for (int i = 0; i < 200; ++i) w.add(i * 256);
    assert(std::isnan(w.dbfs())); // partial window
  } else if (mode == "trend") {
    const auto c = settings();
    oued::Engine engine(c); oued::TelemetryReceiver receiver;
    uint64_t t = 1000;
    for (uint32_t i = 0; i <= 12; ++i) {
      oued_sec::Telemetry tel;
      tel.humidity = 2300; tel.raindrop = 1000; tel.sound = -30;
      tel.water = 90 - double(i); tel.sampleMs = uint32_t(t); tel.ageMs = 3;
      auto frame = sealTelemetry(tel, 1, i + 1);
      oued::Sample s; bool reset = false, advanced = false, due = false;
      oued_sec::Header h;
      assert(receiver.accept(frame.data(), frame.size(), KEY_RAQIB, c.staleMs, s, reset, advanced, due, h) == oued_sec::Reject::None);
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
