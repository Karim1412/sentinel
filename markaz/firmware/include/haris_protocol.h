#pragma once
// Markaz <-> Harris LoRa protocol: AES-128-GCM binary frames
// (secure_frame.h) with the pairwise Markaz-Harris key. Plaintext JSON
// alert/hello/ack frames are no longer accepted on the radio link.
// This interface carries display/voice intentions, never an electrical
// relay command: Harris shows the status, local Markaz rules decided it.
#include <stdint.h>
#include <string.h>
#include "engine.h"
#include "secure_frame.h"

namespace haris {

struct Message {
  uint32_t epoch = 0, counter = 0;   // Markaz boot epoch + frame counter (header)
  uint32_t ttlMs = 0;
  uint32_t challenge = 0;            // echo of the current Harris hello challenge
  oued::Status status = oued::UNKNOWN;
  bool fresh = false, held = false, tamper = false, demo = false;
  int32_t levelMm = -1;              // level in 0.1 cm (legacy field name), -1 = unavailable
  int32_t etaSec = -1;
  uint32_t evidenceEpoch = 0;        // telemetry frame that caused this decision (0/0 = none yet)
  uint32_t evidenceCounter = 0;
};
struct Ack {
  uint32_t ackedEpoch = 0, ackedCounter = 0;
  bool displayed = false, played = false;
};

inline size_t encodeAlert(const Message &m, const uint8_t key[oued_sec::KEY_SIZE],
                          uint8_t *out, size_t capacity) {
  if (!m.ttlMs || m.ttlMs > 300000 || !m.challenge) return 0;
  oued_sec::AlertPayload a;
  a.status = uint8_t(m.status <= oued::OVERFLOW ? m.status : oued::UNKNOWN);
  a.flags = uint8_t((m.fresh ? oued_sec::ALERT_FLAG_FRESH : 0) |
                    (m.held ? oued_sec::ALERT_FLAG_HELD : 0) |
                    (m.tamper ? oued_sec::ALERT_FLAG_TAMPER : 0) |
                    (m.demo ? oued_sec::ALERT_FLAG_DEMO : 0));
  a.levelX10 = (m.levelMm >= 0 && m.levelMm <= 4000) ? int16_t(m.levelMm) : int16_t(-32768);
  a.etaSec = (m.etaSec >= 0 && m.etaSec <= 1800) ? int16_t(m.etaSec) : int16_t(-1);
  a.ttlSec = uint16_t((m.ttlMs + 999) / 1000);
  a.challenge = m.challenge;
  a.evidenceEpoch = m.evidenceEpoch;
  a.evidenceCounter = m.evidenceCounter;
  uint8_t plain[oued_sec::ALERT_PAYLOAD];
  oued_sec::packAlert(a, plain);
  const oued_sec::Header header{oued_sec::NODE_MARKAZ, oued_sec::MSG_ALERT, m.epoch, m.counter};
  size_t outLen = 0;
  return oued_sec::seal(key, header, plain, sizeof(plain), out, capacity, outLen) ? outLen : 0;
}

// Verify tag -> anti-replay (epoch/counter) -> plausibility, in that order.
// The guard is updated only by a frame that passed the GCM tag check.
inline oued_sec::Reject decodeAlert(const uint8_t *data, size_t n,
                                    const uint8_t key[oued_sec::KEY_SIZE],
                                    oued_sec::ReplayGuard &guard, Message &m) {
  uint8_t plain[oued_sec::ALERT_PAYLOAD];
  size_t plainLen = 0;
  oued_sec::Header header;
  oued_sec::Reject reject = oued_sec::Reject::None;
  if (!oued_sec::open(key, data, n, plain, sizeof(plain), plainLen, header, reject)) return reject;
  if (header.node != oued_sec::NODE_MARKAZ || header.type != oued_sec::MSG_ALERT)
    return oued_sec::Reject::BadTypeOrNode;
  bool advanced = false, checkpoint = false;
  reject = guard.check(header, advanced, checkpoint);
  if (reject != oued_sec::Reject::None) return reject;
  oued_sec::AlertPayload a;
  if (!oued_sec::unpackAlert(plain, a)) return oued_sec::Reject::Implausible;
  m = Message();
  m.epoch = header.epoch;
  m.counter = header.counter;
  m.status = oued::Status(a.status);
  m.fresh = (a.flags & oued_sec::ALERT_FLAG_FRESH) != 0;
  m.held = (a.flags & oued_sec::ALERT_FLAG_HELD) != 0;
  m.tamper = (a.flags & oued_sec::ALERT_FLAG_TAMPER) != 0;
  m.demo = (a.flags & oued_sec::ALERT_FLAG_DEMO) != 0;
  m.levelMm = a.levelX10 == -32768 ? -1 : a.levelX10;
  m.etaSec = a.etaSec;
  m.ttlMs = uint32_t(a.ttlSec) * 1000;
  m.challenge = a.challenge;
  m.evidenceEpoch = a.evidenceEpoch;
  m.evidenceCounter = a.evidenceCounter;
  return oued_sec::Reject::None;
}

inline size_t encodeHello(uint32_t challenge, const uint8_t key[oued_sec::KEY_SIZE],
                          uint32_t epoch, uint32_t counter, uint32_t fingerprint,
                          uint8_t *out, size_t capacity) {
  if (!challenge) return 0;
  uint8_t plain[oued_sec::HELLO_PAYLOAD];
  oued_sec::packHello(challenge, fingerprint, plain);
  const oued_sec::Header header{oued_sec::NODE_HARRIS, oued_sec::MSG_HELLO, epoch, counter};
  size_t outLen = 0;
  return oued_sec::seal(key, header, plain, sizeof(plain), out, capacity, outLen) ? outLen : 0;
}

inline oued_sec::Reject decodeHello(const uint8_t *data, size_t n,
                                    const uint8_t key[oued_sec::KEY_SIZE],
                                    oued_sec::ReplayGuard &guard, uint32_t &challenge,
                                    bool *epochAdvanced = nullptr, bool *checkpointDue = nullptr,
                                    uint32_t expectedFingerprint = 0) {
  uint8_t plain[oued_sec::HELLO_PAYLOAD];
  size_t plainLen = 0;
  oued_sec::Header header;
  oued_sec::Reject reject = oued_sec::Reject::None;
  if (!oued_sec::open(key, data, n, plain, sizeof(plain), plainLen, header, reject)) return reject;
  if (header.node != oued_sec::NODE_HARRIS || header.type != oued_sec::MSG_HELLO)
    return oued_sec::Reject::BadTypeOrNode;
  bool advanced = false, checkpoint = false;
  reject = guard.check(header, advanced, checkpoint);
  if (epochAdvanced) *epochAdvanced = advanced;
  if (checkpointDue) *checkpointDue = checkpoint;
  if (reject != oued_sec::Reject::None) return reject;
  challenge = oued_sec::unpackHello(plain);
  if (!challenge) return oued_sec::Reject::Implausible;
  if (expectedFingerprint && oued_sec::unpackHelloFingerprint(plain) != expectedFingerprint)
    return oued_sec::Reject::Implausible; // right key, wrong configuration generation
  return oued_sec::Reject::None;
}

inline size_t encodeAck(const Ack &ack, const uint8_t key[oued_sec::KEY_SIZE],
                        uint32_t epoch, uint32_t counter,
                        uint8_t *out, size_t capacity) {
  uint8_t flags = uint8_t((ack.displayed ? oued_sec::ACK_FLAG_DISPLAYED : 0) |
                          (ack.played ? oued_sec::ACK_FLAG_PLAYED : 0));
  uint8_t plain[oued_sec::ACK_PAYLOAD];
  oued_sec::packAck(ack.ackedCounter, ack.ackedEpoch, flags, plain);
  const oued_sec::Header header{oued_sec::NODE_HARRIS, oued_sec::MSG_ACK, epoch, counter};
  size_t outLen = 0;
  return oued_sec::seal(key, header, plain, sizeof(plain), out, capacity, outLen) ? outLen : 0;
}

inline oued_sec::Reject decodeAck(const uint8_t *data, size_t n,
                                  const uint8_t key[oued_sec::KEY_SIZE],
                                  oued_sec::ReplayGuard &guard, Ack &ack,
                                  bool *epochAdvanced = nullptr, bool *checkpointDue = nullptr) {
  uint8_t plain[oued_sec::ACK_PAYLOAD];
  size_t plainLen = 0;
  oued_sec::Header header;
  oued_sec::Reject reject = oued_sec::Reject::None;
  if (!oued_sec::open(key, data, n, plain, sizeof(plain), plainLen, header, reject)) return reject;
  if (header.node != oued_sec::NODE_HARRIS || header.type != oued_sec::MSG_ACK)
    return oued_sec::Reject::BadTypeOrNode;
  bool advanced = false, checkpoint = false;
  reject = guard.check(header, advanced, checkpoint);
  if (epochAdvanced) *epochAdvanced = advanced;
  if (checkpointDue) *checkpointDue = checkpoint;
  if (reject != oued_sec::Reject::None) return reject;
  uint8_t flags = 0;
  if (!oued_sec::unpackAck(plain, ack.ackedCounter, ack.ackedEpoch, flags))
    return oued_sec::Reject::Implausible;
  ack.displayed = (flags & oued_sec::ACK_FLAG_DISPLAYED) != 0;
  ack.played = (flags & oued_sec::ACK_FLAG_PLAYED) != 0;
  return oued_sec::Reject::None;
}

} // namespace haris
