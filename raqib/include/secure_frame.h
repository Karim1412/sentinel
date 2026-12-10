#pragma once
// AES-128-GCM secure LoRa frame (cybersecurity slides 09-10).
//
// Wire format (all multi-byte fields little-endian):
//   header  11 B, cleartext but signed as GCM AAD:
//             node_id u16 | msg_type u8 | boot_epoch u32 | counter u32
//   payload encrypted, type-specific fixed size (see below)
//   tag     GCM tag: 8 B for telemetry/hello, 16 B for alert/ack
//
// Nonce (12 B, never transmitted, rebuilt by the receiver):
//   node_id(2) | boot_epoch(4) | counter(4) | 0x00 0x00
// boot_epoch is bumped in flash on every reboot and counter starts at 1 and
// only increases within an epoch, so a (key, nonce) pair never repeats.
//
// Verify-then-parse pipeline (slide 09): the GCM tag is checked first, then
// epoch/counter replay state, then expiry/plausibility. Nothing in a frame
// is acted on before all three pass. Counting happens inside gcmDecrypt
// below (mbedTLS on ESP32, reference implementation in host tests only).
//
// This header is identical in raqib/include and markaz/firmware/include;
// tests/test_link.py asserts the copies stay byte-identical.

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace oued_sec {

constexpr uint16_t NODE_RAQIB = 0x0001;
constexpr uint16_t NODE_MARKAZ = 0x0002;
constexpr uint16_t NODE_HARRIS = 0x0003;

constexpr uint8_t MSG_TELEMETRY = 0x01; // Raqib  -> Markaz
constexpr uint8_t MSG_ALERT = 0x02;     // Markaz -> Harris (actuation display)
constexpr uint8_t MSG_HELLO = 0x03;     // Harris -> Markaz (liveness/challenge)
constexpr uint8_t MSG_ACK = 0x04;       // Harris -> Markaz (receipt)

constexpr size_t HEADER_SIZE = 11;
constexpr size_t NONCE_SIZE = 12;
constexpr size_t KEY_SIZE = 16;
constexpr size_t TELEMETRY_PAYLOAD = 16;
constexpr size_t ALERT_PAYLOAD = 20;
constexpr size_t HELLO_PAYLOAD = 8;
constexpr size_t ACK_PAYLOAD = 12;

// Status codes mirror oued::Status in markaz/firmware/include/engine.h.
constexpr uint8_t STATUS_UNKNOWN = 0;
constexpr uint8_t STATUS_MONITORING = 1;
constexpr uint8_t STATUS_WARNING = 2;
constexpr uint8_t STATUS_HIGH_WARNING = 3;
constexpr uint8_t STATUS_URGENT = 4;
constexpr uint8_t STATUS_OVERFLOW = 5;

constexpr uint8_t TELEMETRY_FLAG_TAMPER = 0x01;
constexpr uint8_t ALERT_FLAG_FRESH = 0x01;
constexpr uint8_t ALERT_FLAG_HELD = 0x02;
constexpr uint8_t ALERT_FLAG_TAMPER = 0x04;
constexpr uint8_t ALERT_FLAG_DEMO = 0x08;
constexpr uint8_t ACK_FLAG_DISPLAYED = 0x01;
constexpr uint8_t ACK_FLAG_PLAYED = 0x02;

struct Header {
  uint16_t node = 0;
  uint8_t type = 0;
  uint32_t epoch = 0;
  uint32_t counter = 0;
};

enum class Reject {
  None,
  TooShort,
  BadTypeOrNode,
  BadLength,
  BadTag,
  BadEpochCounter,
  Replay,
  StaleEpoch,
  Expired,
  Implausible,
};

inline const char *rejectName(Reject r) {
  switch (r) {
    case Reject::None: return "none";
    case Reject::TooShort: return "too_short";
    case Reject::BadTypeOrNode: return "bad_type_or_node";
    case Reject::BadLength: return "bad_length";
    case Reject::BadTag: return "gcm_tag_failed";
    case Reject::BadEpochCounter: return "bad_epoch_or_counter";
    case Reject::Replay: return "replay_rejected";
    case Reject::StaleEpoch: return "stale_epoch";
    case Reject::Expired: return "expired_sample";
    case Reject::Implausible: return "implausible_payload";
  }
  return "unknown";
}

// Platform crypto backend. ESP32 firmware uses mbedTLS (secure_crypto.cpp in
// each firmware src/); host tests link the reference implementation in
// tests/secure_crypto_host.cpp, which is never compiled into firmware.
bool gcmEncrypt(const uint8_t key[KEY_SIZE], const uint8_t nonce[NONCE_SIZE],
                const uint8_t *aad, size_t aadLen,
                const uint8_t *plain, size_t plainLen,
                uint8_t *cipher, uint8_t *tag, size_t tagLen);
bool gcmDecrypt(const uint8_t key[KEY_SIZE], const uint8_t nonce[NONCE_SIZE],
                const uint8_t *aad, size_t aadLen,
                const uint8_t *cipher, size_t cipherLen,
                const uint8_t *tag, size_t tagLen,
                uint8_t *plain);

// SHA-256 backend (same platform split as GCM above). Used only for
// non-secret provisioning fingerprints, never for authentication decisions
// on their own: the GCM tag remains the authentication check.
void sha256(const uint8_t *data, size_t len, uint8_t out[32]);

inline bool knownNode(uint16_t node) {
  return node == NODE_RAQIB || node == NODE_MARKAZ || node == NODE_HARRIS;
}
inline size_t payloadSizeFor(uint8_t type) {
  switch (type) {
    case MSG_TELEMETRY: return TELEMETRY_PAYLOAD;
    case MSG_ALERT: return ALERT_PAYLOAD;
    case MSG_HELLO: return HELLO_PAYLOAD;
    case MSG_ACK: return ACK_PAYLOAD;
  }
  return 0;
}
inline size_t tagSizeFor(uint8_t type) {
  switch (type) {
    case MSG_TELEMETRY: return 8; // telemetry: 8 B per slide 10
    case MSG_HELLO: return 8;
    case MSG_ALERT: return 16;    // actuation messages: full 16 B tag
    case MSG_ACK: return 16;
  }
  return 0;
}
inline size_t frameSizeFor(uint8_t type) {
  const size_t payload = payloadSizeFor(type);
  return payload ? HEADER_SIZE + payload + tagSizeFor(type) : 0;
}

inline void put16le(uint8_t *p, uint16_t v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }
inline void put32le(uint8_t *p, uint32_t v) {
  p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24);
}
inline uint16_t get16le(const uint8_t *p) { return uint16_t(p[0] | (uint16_t(p[1]) << 8)); }
inline uint32_t get32le(const uint8_t *p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

// First 4 bytes (little-endian u32) of SHA-256(key), a non-secret
// fingerprint identifying which provisioned key a board is running.
inline uint32_t keyFingerprint(const uint8_t key[KEY_SIZE]) {
  uint8_t digest[32];
  sha256(key, KEY_SIZE, digest);
  return get32le(digest);
}
// First 4 bytes of SHA-256(key || configId): binds a hello to the exact
// provisioned configuration generation, not just the key.
inline uint32_t helloFingerprint(const uint8_t key[KEY_SIZE], const char *configId) {
  uint8_t buffer[16 + 64];
  size_t len = KEY_SIZE;
  memcpy(buffer, key, KEY_SIZE);
  if (configId) {
    for (const char *p = configId; *p && len < sizeof(buffer); ++p) buffer[len++] = uint8_t(*p);
  }
  uint8_t digest[32];
  sha256(buffer, len, digest);
  return get32le(digest);
}

inline void buildNonce(const Header &h, uint8_t nonce[NONCE_SIZE]) {
  put16le(nonce, h.node);
  put32le(nonce + 2, h.epoch);
  put32le(nonce + 6, h.counter);
  nonce[10] = 0;
  nonce[11] = 0;
}
inline void writeHeader(const Header &h, uint8_t out[HEADER_SIZE]) {
  put16le(out, h.node);
  out[2] = h.type;
  put32le(out + 3, h.epoch);
  put32le(out + 7, h.counter);
}
inline bool readHeader(const uint8_t *data, size_t len, Header &h) {
  if (!data || len < HEADER_SIZE) return false;
  h.node = get16le(data);
  h.type = data[2];
  h.epoch = get32le(data + 3);
  h.counter = get32le(data + 7);
  return knownNode(h.node) && payloadSizeFor(h.type) != 0 && h.epoch != 0 && h.counter != 0;
}

// Seal one frame. plainLen must equal payloadSizeFor(header.type).
inline bool seal(const uint8_t key[KEY_SIZE], const Header &h,
                 const uint8_t *plain, size_t plainLen,
                 uint8_t *out, size_t outCap, size_t &outLen) {
  outLen = 0;
  const size_t payload = payloadSizeFor(h.type);
  if (!knownNode(h.node) || !payload || plainLen != payload || h.epoch == 0 ||
      h.counter == 0 || !plain || !out || outCap < HEADER_SIZE + payload + tagSizeFor(h.type))
    return false;
  uint8_t nonce[NONCE_SIZE];
  buildNonce(h, nonce);
  writeHeader(h, out);
  outLen = HEADER_SIZE + payload + tagSizeFor(h.type);
  return gcmEncrypt(key, nonce, out, HEADER_SIZE, plain, plainLen,
                    out + HEADER_SIZE, out + HEADER_SIZE + payload,
                    tagSizeFor(h.type));
}

// Cryptographic open only: header sanity, exact length for the type, then
// GCM tag verification. Replay/expiry/plausibility are the caller's next
// steps (see ReplayGuard and the payload unpackers).
inline bool open(const uint8_t key[KEY_SIZE], const uint8_t *data, size_t len,
                 uint8_t *plain, size_t plainCap, size_t &plainLen,
                 Header &header, Reject &reject) {
  plainLen = 0;
  reject = Reject::None;
  if (!data || len < HEADER_SIZE) { reject = Reject::TooShort; return false; }
  if (!readHeader(data, len, header)) { reject = Reject::BadEpochCounter; return false; }
  const size_t payload = payloadSizeFor(header.type);
  if (len != HEADER_SIZE + payload + tagSizeFor(header.type)) {
    reject = Reject::BadLength; return false;
  }
  if (!plain || plainCap < payload) { reject = Reject::BadLength; return false; }
  uint8_t nonce[NONCE_SIZE];
  buildNonce(header, nonce);
  if (!gcmDecrypt(key, nonce, data, HEADER_SIZE,
                  data + HEADER_SIZE, payload,
                  data + HEADER_SIZE + payload, tagSizeFor(header.type), plain)) {
    reject = Reject::BadTag; return false;
  }
  plainLen = payload;
  return true;
}

// Per-peer anti-replay state. A new epoch must be higher than every epoch
// accepted before (including epochs persisted across a receiver reboot);
// within an epoch the counter must strictly increase.
class ReplayGuard {
 public:
  // Restore the persisted high-water epoch (and a periodic counter
  // checkpoint) after a receiver reboot. Epoch 0 means nothing persisted.
  void restore(uint32_t persistedEpoch, uint32_t checkpointCounter) {
    persistedEpoch_ = persistedEpoch;
    checkpointCounter_ = checkpointCounter;
    have_ = false;
    lastEpoch_ = 0;
    lastCounter_ = 0;
  }
  // Returns Reject::None when the frame may proceed to expiry/plausibility.
  Reject check(const Header &h, bool &epochAdvanced, bool &checkpointDue) {
    epochAdvanced = false;
    checkpointDue = false;
    if (h.epoch == 0 || h.counter == 0) return Reject::BadEpochCounter;
    if (have_) {
      if (h.epoch < lastEpoch_) return Reject::StaleEpoch;
      if (h.epoch == lastEpoch_ && h.counter <= lastCounter_) return Reject::Replay;
    } else {
      if (h.epoch < persistedEpoch_) return Reject::StaleEpoch;
      if (h.epoch == persistedEpoch_ && persistedEpoch_ != 0 &&
          checkpointCounter_ != 0 && h.counter <= checkpointCounter_)
        return Reject::Replay;
    }
    epochAdvanced = !have_ ? (h.epoch != persistedEpoch_) : (h.epoch != lastEpoch_);
    lastEpoch_ = h.epoch;
    lastCounter_ = h.counter;
    have_ = true;
    if (epochAdvanced) persistedEpoch_ = h.epoch;
    checkpointDue = epochAdvanced || (h.counter % 16) == 0;
    return Reject::None;
  }
  uint32_t epoch() const { return lastEpoch_; }
  uint32_t counter() const { return lastCounter_; }
  bool have() const { return have_; }

 private:
  uint32_t lastEpoch_ = 0, lastCounter_ = 0;
  uint32_t persistedEpoch_ = 0, checkpointCounter_ = 0;
  bool have_ = false;
};

// ---------------- Telemetry payload (Raqib -> Markaz, 16 B) ----------------
// humidity u16 ADC | raindrop u16 ADC | water u16 (0.1 cm) | sound i16 (0.1 dBFS)
// sample_ms u32 (sender uptime, truncated) | age_ms u16 | flags u8 | reserved u8
// Invalid/unmeasured fields use sentinels (0xFFFF / INT16_MIN), never a guess.
struct Telemetry {
  double humidity = 0, raindrop = 0, water = 0, sound = 0; // NAN when invalid (set by unpack)
  uint32_t sampleMs = 0;
  uint16_t ageMs = 0;
  uint8_t flags = 0;
  bool humidityValid = false, raindropValid = false, waterValid = false, soundValid = false;
};

inline bool finiteValue(double v) { return v == v && v <= 1e308 && v >= -1e308; }

inline uint16_t packAdc(double v, bool &valid) {
  valid = finiteValue(v) && v >= 0 && v <= 4095 && v == double(int64_t(v));
  return valid ? uint16_t(v) : uint16_t(0xFFFF);
}
inline uint16_t packTenths(double v, double lo, double hi, bool &valid) {
  valid = finiteValue(v) && v >= lo && v <= hi;
  if (!valid) return uint16_t(0xFFFF);
  long scaled = long(v * 10.0 + (v >= 0 ? 0.5 : -0.5));
  return uint16_t(scaled);
}

inline void packTelemetry(const Telemetry &t, uint8_t out[TELEMETRY_PAYLOAD]) {
  bool ok = false;
  put16le(out + 0, packAdc(t.humidity, ok));
  put16le(out + 2, packAdc(t.raindrop, ok));
  put16le(out + 4, packTenths(t.water, 2.0, 400.0, ok));
  bool soundOk = finiteValue(t.sound) && t.sound >= -120.0 && t.sound <= 0.0;
  int16_t soundScaled = soundOk ? int16_t(t.sound * 10.0 + (t.sound >= 0 ? 0.5 : -0.5))
                                : int16_t(-32768);
  out[6] = uint8_t(soundScaled);
  out[7] = uint8_t(soundScaled >> 8);
  put32le(out + 8, t.sampleMs);
  put16le(out + 12, t.ageMs);
  out[14] = t.flags;
  out[15] = 0;
}

// Strict plausibility: a non-sentinel value outside its physical range
// rejects the whole frame. Sentinels decode to validity=false + NAN caller-side.
inline bool unpackTelemetry(const uint8_t in[TELEMETRY_PAYLOAD], Telemetry &t) {
  t = Telemetry();
  const uint16_t humidity = get16le(in + 0);
  const uint16_t raindrop = get16le(in + 2);
  const uint16_t water = get16le(in + 4);
  const int16_t sound = int16_t(get16le(in + 6));
  if (humidity != 0xFFFF && humidity > 4095) return false;
  if (raindrop != 0xFFFF && raindrop > 4095) return false;
  if (water != 0xFFFF && (water < 20 || water > 4000)) return false;
  if (sound != -32768 && (sound < -1200 || sound > 0)) return false;
  t.humidityValid = humidity != 0xFFFF;
  t.raindropValid = raindrop != 0xFFFF;
  t.waterValid = water != 0xFFFF;
  t.soundValid = sound != -32768;
  t.humidity = t.humidityValid ? double(humidity) : 0;
  t.raindrop = t.raindropValid ? double(raindrop) : 0;
  t.water = t.waterValid ? water / 10.0 : 0;
  t.sound = t.soundValid ? sound / 10.0 : 0;
  t.sampleMs = get32le(in + 8);
  t.ageMs = get16le(in + 12);
  t.flags = in[14];
  return true;
}

// ---------------- Alert payload (Markaz -> Harris, 20 B) ----------------
// status u8 | flags u8 | level i16 (0.1 cm, INT16_MIN invalid)
// eta_s i16 (-1 invalid) | ttl_s u16 | hello challenge echo u32
// evidence telemetry epoch u32 | evidence telemetry counter u32 (0/0 = none yet)
struct AlertPayload {
  uint8_t status = STATUS_UNKNOWN;
  uint8_t flags = 0;
  int16_t levelX10 = -32768;
  int16_t etaSec = -1;
  uint16_t ttlSec = 0;
  uint32_t challenge = 0;
  uint32_t evidenceEpoch = 0;
  uint32_t evidenceCounter = 0;
};

inline void packAlert(const AlertPayload &a, uint8_t out[ALERT_PAYLOAD]) {
  out[0] = a.status;
  out[1] = a.flags;
  put16le(out + 2, uint16_t(a.levelX10));
  put16le(out + 4, uint16_t(a.etaSec));
  put16le(out + 6, a.ttlSec);
  put32le(out + 8, a.challenge);
  put32le(out + 12, a.evidenceEpoch);
  put32le(out + 16, a.evidenceCounter);
}
inline bool unpackAlert(const uint8_t in[ALERT_PAYLOAD], AlertPayload &a) {
  a.status = in[0];
  a.flags = in[1];
  a.levelX10 = int16_t(get16le(in + 2));
  a.etaSec = int16_t(get16le(in + 4));
  a.ttlSec = get16le(in + 6);
  a.challenge = get32le(in + 8);
  a.evidenceEpoch = get32le(in + 12);
  a.evidenceCounter = get32le(in + 16);
  if (a.status > STATUS_OVERFLOW) return false;
  if (a.levelX10 != -32768 && (a.levelX10 < 0 || a.levelX10 > 4000)) return false;
  if (a.etaSec != -1 && (a.etaSec < 0 || a.etaSec > 1800)) return false;
  if (a.ttlSec == 0 || a.ttlSec > 300) return false;
  if ((a.evidenceEpoch == 0) != (a.evidenceCounter == 0)) return false;
  return true;
}

// ---------------- Hello payload (Harris -> Markaz, 8 B) ----------------
// challenge u32 | provisioning fingerprint u32 (SHA-256(key||configId)[:4])
inline void packHello(uint32_t challenge, uint32_t fingerprint, uint8_t out[HELLO_PAYLOAD]) {
  put32le(out, challenge);
  put32le(out + 4, fingerprint);
}
inline uint32_t unpackHello(const uint8_t in[HELLO_PAYLOAD]) { return get32le(in); }
inline uint32_t unpackHelloFingerprint(const uint8_t in[HELLO_PAYLOAD]) { return get32le(in + 4); }

// ---------------- Ack payload (Harris -> Markaz, 12 B) ----------------
// acked_counter u32 | acked_epoch u32 | flags u8 | reserved 3 B
inline void packAck(uint32_t ackedCounter, uint32_t ackedEpoch, uint8_t flags,
                    uint8_t out[ACK_PAYLOAD]) {
  put32le(out, ackedCounter);
  put32le(out + 4, ackedEpoch);
  out[8] = flags;
  out[9] = out[10] = out[11] = 0;
}
inline bool unpackAck(const uint8_t in[ACK_PAYLOAD], uint32_t &ackedCounter,
                      uint32_t &ackedEpoch, uint8_t &flags) {
  ackedCounter = get32le(in);
  ackedEpoch = get32le(in + 4);
  flags = in[8];
  return ackedCounter != 0 && ackedEpoch != 0;
}

} // namespace oued_sec
