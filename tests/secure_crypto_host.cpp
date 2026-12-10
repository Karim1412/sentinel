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

// ---- SHA-256 (host reference, for fingerprint helpers only) ----

inline uint32_t rotr32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void sha256Block(uint32_t state[8], const uint8_t block[64]) {
  static const uint32_t K[64] = {
      0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
      0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
      0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
      0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
      0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
      0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
      0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
      0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};
  uint32_t w[64];
  for (int i = 0; i < 16; ++i)
    w[i] = (uint32_t(block[i*4]) << 24) | (uint32_t(block[i*4+1]) << 16) |
           (uint32_t(block[i*4+2]) << 8) | block[i*4+3];
  for (int i = 16; i < 64; ++i) {
    const uint32_t s0 = rotr32(w[i-15],7) ^ rotr32(w[i-15],18) ^ (w[i-15] >> 3);
    const uint32_t s1 = rotr32(w[i-2],17) ^ rotr32(w[i-2],19) ^ (w[i-2] >> 10);
    w[i] = w[i-16] + s0 + w[i-7] + s1;
  }
  uint32_t a,b,c,d,e,f,g,h;
  a=state[0];b=state[1];c=state[2];d=state[3];e=state[4];f=state[5];g=state[6];h=state[7];
  for (int i = 0; i < 64; ++i) {
    const uint32_t S1 = rotr32(e,6) ^ rotr32(e,11) ^ rotr32(e,25);
    const uint32_t ch = (e & f) ^ (~e & g);
    const uint32_t t1 = h + S1 + ch + K[i] + w[i];
    const uint32_t S0 = rotr32(a,2) ^ rotr32(a,13) ^ rotr32(a,22);
    const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const uint32_t t2 = S0 + maj;
    h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
  }
  state[0]+=a;state[1]+=b;state[2]+=c;state[3]+=d;state[4]+=e;state[5]+=f;state[6]+=g;state[7]+=h;
}

void sha256All(const uint8_t *data, size_t len, uint8_t out[32]) {
  uint32_t state[8] = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
                       0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
  size_t offset = 0;
  while (len - offset >= 64) { sha256Block(state, data + offset); offset += 64; }
  uint8_t tail[128] = {0};
  const size_t rem = len - offset;
  if (rem) memcpy(tail, data + offset, rem);
  tail[rem] = 0x80;
  const size_t tailLen = rem < 56 ? 64 : 128;
  const uint64_t bits = uint64_t(len) * 8;
  for (int i = 0; i < 8; ++i) tail[tailLen - 1 - i] = uint8_t(bits >> (8 * i));
  sha256Block(state, tail);
  if (tailLen == 128) sha256Block(state, tail + 64);
  for (int i = 0; i < 8; ++i) {
    out[i*4] = uint8_t(state[i] >> 24); out[i*4+1] = uint8_t(state[i] >> 16);
    out[i*4+2] = uint8_t(state[i] >> 8); out[i*4+3] = uint8_t(state[i]);
  }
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

void sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
  sha256All(data, len, out);
}

} // namespace oued_sec
