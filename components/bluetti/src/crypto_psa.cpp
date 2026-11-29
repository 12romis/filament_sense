#include "bluetti/crypto.hpp"

#include <cstring>

#include "psa/crypto.h"

namespace fsense::bluetti::crypto {
namespace {

constexpr psa_algorithm_t kSignAlg = PSA_ALG_ECDSA(PSA_ALG_SHA_256);

// Imported keys live only for one operation.
class Key {
 public:
  Key(psa_key_type_t type, psa_key_usage_t usage, psa_algorithm_t alg, const uint8_t* data, std::size_t len,
      std::size_t bits = 0) {
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, type);
    psa_set_key_usage_flags(&attr, usage);
    psa_set_key_algorithm(&attr, alg);
    if (bits != 0) psa_set_key_bits(&attr, bits);
    ok_ = psa_import_key(&attr, data, len, &id_) == PSA_SUCCESS;
  }
  ~Key() {
    if (ok_) psa_destroy_key(id_);
  }
  Key(const Key&) = delete;
  Key& operator=(const Key&) = delete;
  bool ok() const { return ok_; }
  psa_key_id_t id() const { return id_; }

 private:
  psa_key_id_t id_ = PSA_KEY_ID_NULL;
  bool ok_ = false;
};

constexpr psa_key_type_t kEccPair = PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1);
constexpr psa_key_type_t kEccPublic = PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1);

void uncompressed(const uint8_t raw[64], uint8_t out[65]) {
  out[0] = 0x04;
  std::memcpy(out + 1, raw, 64);
}

}  // namespace

bool init() { return psa_crypto_init() == PSA_SUCCESS; }

bool md5(const uint8_t* data, std::size_t len, uint8_t out[16]) {
  std::size_t out_len = 0;
  return psa_hash_compute(PSA_ALG_MD5, data, len, out, 16, &out_len) == PSA_SUCCESS && out_len == 16;
}

bool aesCbc(bool encrypt, const uint8_t* key, std::size_t key_len, const uint8_t iv[16], const uint8_t* in,
            std::size_t len, uint8_t* out) {
  if (len % 16 != 0) return false;
  const Key k(PSA_KEY_TYPE_AES, encrypt ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT, PSA_ALG_CBC_NO_PADDING, key,
              key_len);
  if (!k.ok()) return false;
  psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
  psa_status_t st = encrypt ? psa_cipher_encrypt_setup(&op, k.id(), PSA_ALG_CBC_NO_PADDING)
                            : psa_cipher_decrypt_setup(&op, k.id(), PSA_ALG_CBC_NO_PADDING);
  if (st == PSA_SUCCESS) st = psa_cipher_set_iv(&op, iv, 16);
  std::size_t produced = 0;
  if (st == PSA_SUCCESS) st = psa_cipher_update(&op, in, len, out, len, &produced);
  std::size_t tail = 0;
  if (st == PSA_SUCCESS) st = psa_cipher_finish(&op, out + produced, len - produced, &tail);
  if (st != PSA_SUCCESS) {
    psa_cipher_abort(&op);
    return false;
  }
  return produced + tail == len;
}

bool generateKeyPair(uint8_t priv[32], uint8_t pub[64]) {
  psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
  psa_set_key_type(&attr, kEccPair);
  psa_set_key_bits(&attr, 256);
  psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_EXPORT);
  psa_key_id_t id = PSA_KEY_ID_NULL;
  if (psa_generate_key(&attr, &id) != PSA_SUCCESS) return false;
  std::size_t len = 0;
  const bool ok = psa_export_key(id, priv, 32, &len) == PSA_SUCCESS && len == 32;
  psa_destroy_key(id);
  return ok && publicFromPrivate(priv, pub);
}

bool publicFromPrivate(const uint8_t priv[32], uint8_t pub[64]) {
  const Key k(kEccPair, 0, 0, priv, 32, 256);
  if (!k.ok()) return false;
  uint8_t buf[65];
  std::size_t len = 0;
  if (psa_export_public_key(k.id(), buf, sizeof(buf), &len) != PSA_SUCCESS || len != 65) return false;
  std::memcpy(pub, buf + 1, 64);
  return true;
}

bool ecdsaSign(const uint8_t priv[32], const uint8_t* msg, std::size_t len, uint8_t sig[64]) {
  const Key k(kEccPair, PSA_KEY_USAGE_SIGN_MESSAGE, kSignAlg, priv, 32, 256);
  std::size_t sig_len = 0;
  return k.ok() && psa_sign_message(k.id(), kSignAlg, msg, len, sig, 64, &sig_len) == PSA_SUCCESS &&
         sig_len == 64;
}

bool ecdsaVerify(const uint8_t pub[64], const uint8_t* msg, std::size_t len, const uint8_t sig[64]) {
  uint8_t point[65];
  uncompressed(pub, point);
  const Key k(kEccPublic, PSA_KEY_USAGE_VERIFY_MESSAGE, kSignAlg, point, sizeof(point), 256);
  return k.ok() && psa_verify_message(k.id(), kSignAlg, msg, len, sig, 64) == PSA_SUCCESS;
}

bool ecdh(const uint8_t priv[32], const uint8_t peer_pub[64], uint8_t secret[32]) {
  const Key k(kEccPair, PSA_KEY_USAGE_DERIVE, PSA_ALG_ECDH, priv, 32, 256);
  if (!k.ok()) return false;
  uint8_t point[65];
  uncompressed(peer_pub, point);
  std::size_t len = 0;
  return psa_raw_key_agreement(PSA_ALG_ECDH, k.id(), point, sizeof(point), secret, 32, &len) == PSA_SUCCESS &&
         len == 32;
}

bool random(uint8_t* out, std::size_t len) { return psa_generate_random(out, len) == PSA_SUCCESS; }

}  // namespace fsense::bluetti::crypto
