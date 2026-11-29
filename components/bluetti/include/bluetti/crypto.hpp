#pragma once

// The primitives the BLUETTI handshake needs, on PSA Crypto (mbedTLS 4 / TF-PSA-Crypto):
// the same code runs in the firmware (IDF mbedtls component) and in the host tests.

#include <cstddef>
#include <cstdint>

namespace fsense::bluetti::crypto {

bool init();  // psa_crypto_init(); safe to call more than once

bool md5(const uint8_t* data, std::size_t len, uint8_t out[16]);

// AES-CBC without padding; key 16 or 32 bytes, len a multiple of 16, in and out may alias.
bool aesCbc(bool encrypt, const uint8_t* key, std::size_t key_len, const uint8_t iv[16], const uint8_t* in,
            std::size_t len, uint8_t* out);

// P-256 keys as raw X||Y (64 bytes) / scalar (32 bytes); signatures as raw r||s (64 bytes).
bool generateKeyPair(uint8_t priv[32], uint8_t pub[64]);
bool publicFromPrivate(const uint8_t priv[32], uint8_t pub[64]);
bool ecdsaSign(const uint8_t priv[32], const uint8_t* msg, std::size_t len, uint8_t sig[64]);
bool ecdsaVerify(const uint8_t pub[64], const uint8_t* msg, std::size_t len, const uint8_t sig[64]);
bool ecdh(const uint8_t priv[32], const uint8_t peer_pub[64], uint8_t secret[32]);

bool random(uint8_t* out, std::size_t len);

}  // namespace fsense::bluetti::crypto
