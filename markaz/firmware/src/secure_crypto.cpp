// ESP32 firmware AES-128-GCM backend (mbedTLS, hardware accelerated where
// available). Identical copies live in raqib/src and markaz/firmware/src;
// tests assert they stay byte-identical. Host tests use the reference
// implementation in tests/secure_crypto_host.cpp instead.
#include "secure_frame.h"
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>

namespace oued_sec {

bool gcmEncrypt(const uint8_t key[KEY_SIZE], const uint8_t nonce[NONCE_SIZE],
                const uint8_t *aad, size_t aadLen,
                const uint8_t *plain, size_t plainLen,
                uint8_t *cipher, uint8_t *tag, size_t tagLen) {
  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  int result = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128);
  if (result == 0)
    result = mbedtls_gcm_crypt_and_tag(&ctx, MBEDTLS_GCM_ENCRYPT, plainLen,
                                       nonce, NONCE_SIZE, aad, aadLen,
                                       plain, cipher, tagLen, tag);
  mbedtls_gcm_free(&ctx);
  return result == 0;
}

bool gcmDecrypt(const uint8_t key[KEY_SIZE], const uint8_t nonce[NONCE_SIZE],
                const uint8_t *aad, size_t aadLen,
                const uint8_t *cipher, size_t cipherLen,
                const uint8_t *tag, size_t tagLen,
                uint8_t *plain) {
  mbedtls_gcm_context ctx;
  mbedtls_gcm_init(&ctx);
  int result = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 128);
  if (result == 0)
    result = mbedtls_gcm_auth_decrypt(&ctx, cipherLen, nonce, NONCE_SIZE,
                                       aad, aadLen, tag, tagLen, cipher, plain);
  mbedtls_gcm_free(&ctx);
  return result == 0;
}

void sha256(const uint8_t *data, size_t len, uint8_t out[32]) {
  mbedtls_md(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), data, len, out);
}

} // namespace oued_sec
