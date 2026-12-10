// Reference AES-128-GCM implementation for HOST TESTS ONLY.
// Firmware always uses mbedTLS (see src/secure_crypto.cpp in each firmware
// project). This file is cross-checked against NIST GCM test vectors and
// Python's cryptography library (OpenSSL) in tests/test_link.py, so a
// passing host test proves the wire format is standard AES-128-GCM and
// interoperates with the firmware backend byte-for-byte.

#include "secure_frame.h"
#include <string.h>

namespace {

// ---- AES-128 encryption (encrypt only; GCM never needs the inverse) ----

uint8_t gfMul(uint8_t a, uint8_t b) {
  uint8_t r = 0;
  while (b) {
    if (b & 1) r ^= a;
    const bool hi = (a & 0x80) != 0;
    a = uint8_t(a << 1);
    if (hi) a ^= 0x1b;
    b = uint8_t(b >> 1);
  }
  return r;
}

struct Aes128 {
  uint8_t sbox[256];
  uint8_t roundKey[176];
  void init(const uint8_t key[16]) {
    // Build the S-box algorithmically: affine transform of the GF inverse.
    for (int i = 0; i < 256; ++i) {
      uint8_t inv = 0;
      if (i != 0) {
        uint8_t result = 1, base = uint8_t(i);
        int exp = 254;
        while (exp) {
          if (exp & 1) result = gfMul(result, base);
          base = gfMul(base, base);
          exp >>= 1;
        }
        inv = result;
      }
      uint8_t s = inv;
      for (int r = 0; r < 4; ++r) s ^= uint8_t((inv << (1 + r)) | (inv >> (7 - r)));
      sbox[i] = uint8_t(s ^ 0x63);
    }
    memcpy(roundKey, key, 16);
    uint8_t rcon = 1;
    for (int word = 4; word < 44; ++word) {
      uint8_t temp[4];
      memcpy(temp, roundKey + (word - 1) * 4, 4);
      if (word % 4 == 0) {
        uint8_t t = temp[0];
        temp[0] = sbox[temp[1]] ^ rcon;
        temp[1] = sbox[temp[2]];
        temp[2] = sbox[temp[3]];
        temp[3] = sbox[t];
        rcon = gfMul(rcon, 2);
      }
      for (int i = 0; i < 4; ++i)
        roundKey[word * 4 + i] = roundKey[(word - 4) * 4 + i] ^ temp[i];
    }
  }
  void encryptBlock(const uint8_t in[16], uint8_t out[16]) const {
    uint8_t state[16];
    for (int i = 0; i < 16; ++i) state[i] = in[i] ^ roundKey[i];
    for (int round = 1; round <= 10; ++round) {
      for (int i = 0; i < 16; ++i) state[i] = sbox[state[i]];
      uint8_t shifted[16];
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) shifted[c * 4 + r] = state[((c + r) % 4) * 4 + r];
      memcpy(state, shifted, 16);
      if (round != 10) {
        for (int c = 0; c < 4; ++c) {
          uint8_t *col = state + c * 4;
          const uint8_t a0 = col[0], a1 = col[1], a2 = col[2], a3 = col[3];
          col[0] = gfMul(a0, 2) ^ gfMul(a1, 3) ^ a2 ^ a3;
          col[1] = a0 ^ gfMul(a1, 2) ^ gfMul(a2, 3) ^ a3;
          col[2] = a0 ^ a1 ^ gfMul(a2, 2) ^ gfMul(a3, 3);
          col[3] = gfMul(a0, 3) ^ a1 ^ a2 ^ gfMul(a3, 2);
        }
      }
      for (int i = 0; i < 16; ++i) state[i] ^= roundKey[round * 16 + i];
    }
    memcpy(out, state, 16);
  }
};

// ---- GHASH (NIST SP 800-38D) ----

void ghashMul(const uint8_t x[16], const uint8_t y[16], uint8_t out[16]) {
  uint8_t z[16] = {0};
  uint8_t v[16];
  memcpy(v, y, 16);
  for (int i = 0; i < 128; ++i) {
    if ((x[i / 8] >> (7 - (i % 8))) & 1)
      for (int j = 0; j < 16; ++j) z[j] ^= v[j];
    const bool carry = (v[15] & 1) != 0;
    for (int j = 15; j > 0; --j) v[j] = uint8_t((v[j] >> 1) | ((v[j - 1] & 1) << 7));
    v[0] = uint8_t(v[0] >> 1);
    if (carry) v[0] ^= 0xe1;
  }
  memcpy(out, z, 16);
}

void ghash(const Aes128 &aes, const uint8_t *aad, size_t aadLen,
           const uint8_t *cipher, size_t cipherLen, uint8_t out[16]) {
  uint8_t h[16];
  const uint8_t zero[16] = {0};
  aes.encryptBlock(zero, h);
  uint8_t y[16] = {0};
  const auto absorb = [&](const uint8_t *data, size_t len) {
    size_t offset = 0;
    while (offset < len) {
      const size_t take = len - offset > 16 ? 16 : len - offset;
      uint8_t block[16] = {0};
      memcpy(block, data + offset, take);
      for (int i = 0; i < 16; ++i) y[i] ^= block[i];
      uint8_t next[16];
      ghashMul(y, h, next);
      memcpy(y, next, 16);
      offset += take;
    }
  };
  absorb(aad, aadLen);
  absorb(cipher, cipherLen);
  uint8_t lengths[16];
  const uint64_t aadBits = uint64_t(aadLen) * 8;
  const uint64_t cipherBits = uint64_t(cipherLen) * 8;
  for (int i = 0; i < 8; ++i) lengths[i] = uint8_t(aadBits >> (56 - 8 * i));
  for (int i = 0; i < 8; ++i) lengths[8 + i] = uint8_t(cipherBits >> (56 - 8 * i));
  for (int i = 0; i < 16; ++i) y[i] ^= lengths[i];
  uint8_t next[16];
  ghashMul(y, h, next);
  memcpy(out, next, 16);
}

void inc32(uint8_t counter[16]) {
  uint32_t value = (uint32_t(counter[12]) << 24) | (uint32_t(counter[13]) << 16) |
                   (uint32_t(counter[14]) << 8) | counter[15];
  ++value;
  counter[12] = uint8_t(value >> 24);
  counter[13] = uint8_t(value >> 16);
  counter[14] = uint8_t(value >> 8);
  counter[15] = uint8_t(value);
}

void cryptCtr(const Aes128 &aes, const uint8_t j0[16], const uint8_t *in,
              size_t len, uint8_t *out) {
  uint8_t counter[16];
  memcpy(counter, j0, 16);
  size_t offset = 0;
  while (offset < len) {
    inc32(counter);
    uint8_t stream[16];
    aes.encryptBlock(counter, stream);
    const size_t take = len - offset > 16 ? 16 : len - offset;
    for (size_t i = 0; i < take; ++i) out[offset + i] = in[offset + i] ^ stream[i];
    offset += take;
  }
}

bool gcmCrypt(bool encrypt, const uint8_t key[16], const uint8_t nonce[12],
              const uint8_t *aad, size_t aadLen, const uint8_t *in, size_t inLen,
              uint8_t *out, const uint8_t *tagIn, uint8_t *tagOut, size_t tagLen) {
  if (tagLen == 0 || tagLen > 16) return false;
  Aes128 aes;
  aes.init(key);
  uint8_t j0[16] = {0};
  memcpy(j0, nonce, 12);
  j0[15] = 1;
  uint8_t fullTag[16];
  if (encrypt) {
    cryptCtr(aes, j0, in, inLen, out);
    uint8_t s[16];
    ghash(aes, aad, aadLen, out, inLen, s);
    uint8_t ej0[16];
    aes.encryptBlock(j0, ej0);
    for (int i = 0; i < 16; ++i) fullTag[i] = s[i] ^ ej0[i];
    memcpy(tagOut, fullTag, tagLen);
    return true;
  }
  uint8_t s[16];
  ghash(aes, aad, aadLen, in, inLen, s);
  uint8_t ej0[16];
  aes.encryptBlock(j0, ej0);
  uint8_t diff = 0;
  for (size_t i = 0; i < tagLen; ++i) diff |= uint8_t((s[i] ^ ej0[i]) ^ tagIn[i]);
  if (diff != 0) return false; // do not release plaintext on tag failure
  cryptCtr(aes, j0, in, inLen, out);
  return true;
}

} // namespace

namespace oued_sec {

bool gcmEncrypt(const uint8_t key[KEY_SIZE], const uint8_t nonce[NONCE_SIZE],
                const uint8_t *aad, size_t aadLen,
                const uint8_t *plain, size_t plainLen,
                uint8_t *cipher, uint8_t *tag, size_t tagLen) {
  return gcmCrypt(true, key, nonce, aad, aadLen, plain, plainLen, cipher, nullptr, tag, tagLen);
}

bool gcmDecrypt(const uint8_t key[KEY_SIZE], const uint8_t nonce[NONCE_SIZE],
                const uint8_t *aad, size_t aadLen,
                const uint8_t *cipher, size_t cipherLen,
                const uint8_t *tag, size_t tagLen,
                uint8_t *plain) {
  return gcmCrypt(false, key, nonce, aad, aadLen, cipher, cipherLen, plain, tag, nullptr, tagLen);
}

} // namespace oued_sec
