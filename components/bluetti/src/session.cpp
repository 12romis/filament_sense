#include "bluetti/session.hpp"

#include <cstring>

#include "bluetti/crypto.hpp"

namespace fsense::bluetti {
namespace {

// Static keys of the BLUETTI app, public in bluetti-bt-lib (bluetooth/encryption.py).
constexpr uint8_t kLocalAesKey[16] = {0x45, 0x9F, 0xC5, 0x35, 0x80, 0x89, 0x41, 0xF1,
                                      0x70, 0x91, 0xE0, 0x99, 0x3E, 0xE3, 0xE9, 0x3D};
// L1: signs our ECDH public key.
constexpr uint8_t kSigningKeyL1[32] = {0x4F, 0x19, 0xA1, 0x6E, 0x3E, 0x87, 0xBD, 0xD9, 0xBD, 0x24, 0xD3,
                                       0xE5, 0x49, 0x5B, 0x88, 0x04, 0x15, 0x11, 0x94, 0x3C, 0xBC, 0x8B,
                                       0x96, 0x9A, 0xDE, 0x96, 0x41, 0xD0, 0xF5, 0x6A, 0xF3, 0x37};
// K2: verifies the station's ECDH public key.
constexpr uint8_t kVerifyKeyK2[64] = {
    0xA7, 0x3A, 0xBF, 0x5D, 0x22, 0x32, 0xC8, 0xC1, 0xC7, 0x2E, 0x68, 0x30, 0x43, 0x43, 0xC2, 0x72,
    0x49, 0x5E, 0x3A, 0x8F, 0xD6, 0xF3, 0x0E, 0xA9, 0x6D, 0xE2, 0xF4, 0xB3, 0xCE, 0x60, 0xB2, 0x51,
    0xEE, 0x21, 0xAC, 0x66, 0x7C, 0xF8, 0xA7, 0x1E, 0x18, 0xB4, 0x6B, 0x66, 0x4E, 0xAE, 0xFF, 0xE3,
    0xC4, 0x89, 0xF2, 0x4F, 0x69, 0x5B, 0x64, 0x11, 0xDB, 0x7E, 0x22, 0xCC, 0xC8, 0x5A, 0x85, 0x94};

constexpr uint8_t kMagic0 = '*';
constexpr uint8_t kMagic1 = '*';
constexpr uint8_t kChallenge = 1;
constexpr uint8_t kChallengeAccepted = 3;
constexpr uint8_t kPeerPubkey = 4;
constexpr uint8_t kPubkeyAccepted = 6;

bool isKex(const uint8_t* d, std::size_t len) { return len >= 6 && d[0] == kMagic0 && d[1] == kMagic1; }

// "**" <body> <sum of body bytes, 16-bit big-endian>
bool kexChecksumOk(const uint8_t* d, std::size_t len) {
  uint32_t sum = 0;
  for (std::size_t i = 2; i < len - 2; ++i) sum += d[i];
  return d[len - 2] == static_cast<uint8_t>(sum >> 8) && d[len - 1] == static_cast<uint8_t>(sum);
}

std::size_t buildKex(const uint8_t* body, std::size_t body_len, uint8_t* out) {
  out[0] = kMagic0;
  out[1] = kMagic1;
  std::memcpy(out + 2, body, body_len);
  uint32_t sum = 0;
  for (std::size_t i = 0; i < body_len; ++i) sum += body[i];
  out[2 + body_len] = static_cast<uint8_t>(sum >> 8);
  out[3 + body_len] = static_cast<uint8_t>(sum);
  return body_len + 4;
}

std::size_t padded(std::size_t n) { return (n + 15U) / 16U * 16U; }

}  // namespace

void Session::reset() {
  phase_ = Phase::kWaitChallenge;
  rx_len_ = tx_len_ = msg_len_ = 0;
  secure_key_.fill(0);
  unsecure_key_.fill(0);
  unsecure_iv_.fill(0);
}

void Session::useLocalKey(const uint8_t priv[32]) {
  std::memcpy(local_priv_.data(), priv, 32);
  fixed_local_key_ = true;
}

Session::Event Session::fail() {
  phase_ = Phase::kFailed;
  rx_len_ = 0;
  return Event::kFailed;
}

std::size_t Session::expectedFrameLen() const {
  if (rx_len_ < 2) return 0;
  const std::size_t data_len = (static_cast<std::size_t>(rx_[0]) << 8) | rx_[1];
  const std::size_t header = phase_ == Phase::kReady ? 6 : 2;  // secure frames carry a 4-byte IV seed
  return header + padded(data_len);
}

Session::Event Session::onNotify(const uint8_t* data, std::size_t len) {
  if (phase_ == Phase::kFailed || len == 0) return Event::kNone;
  if (rx_len_ == 0 && isKex(data, len)) return handlePlain(data, len);
  if (phase_ == Phase::kWaitChallenge) return Event::kNone;  // nothing encrypted before the challenge

  if (rx_len_ + len > rx_.size()) return fail();
  std::memcpy(rx_.data() + rx_len_, data, len);
  rx_len_ += len;
  const std::size_t expected = expectedFrameLen();
  if (expected == 0 || rx_len_ < expected) return Event::kNone;
  if (expected > rx_.size()) return fail();

  std::size_t plain_len = 0;
  const bool ok = decryptFrame(rx_.data(), expected, msg_.data(), plain_len);
  // Anything after the frame starts the next one.
  std::memmove(rx_.data(), rx_.data() + expected, rx_len_ - expected);
  rx_len_ -= expected;
  if (!ok) return fail();
  return handleDecrypted(msg_.data(), plain_len);
}

Session::Event Session::handlePlain(const uint8_t* d, std::size_t len) {
  if (!kexChecksumOk(d, len)) return fail();
  const uint8_t type = d[2];
  if (type == kChallengeAccepted) return Event::kNone;
  if (type != kChallenge || phase_ != Phase::kWaitChallenge || len != 10) return Event::kNone;

  // IV = md5(reversed 4-byte challenge); temporary key = IV xor static key.
  const uint8_t reversed[4] = {d[7], d[6], d[5], d[4]};
  if (!crypto::md5(reversed, 4, unsecure_iv_.data())) return fail();
  for (std::size_t i = 0; i < 16; ++i) unsecure_key_[i] = unsecure_iv_[i] ^ kLocalAesKey[i];

  uint8_t body[6] = {0x02, 0x04};
  std::memcpy(body + 2, unsecure_iv_.data() + 8, 4);
  tx_len_ = buildKex(body, sizeof(body), tx_.data());
  phase_ = Phase::kWaitPeerKey;
  return Event::kWrite;
}

Session::Event Session::handleDecrypted(const uint8_t* p, std::size_t len) {
  if (phase_ == Phase::kReady) {
    msg_len_ = len;
    return Event::kMessage;
  }
  if (!isKex(p, len) || !kexChecksumOk(p, len)) return fail();
  const uint8_t type = p[2];
  const uint8_t* data = p + 4;
  const std::size_t data_len = len - 6;

  if (type == kPeerPubkey && phase_ == Phase::kWaitPeerKey) {
    if (data_len != 128) return fail();
    // The station signs its ECDH key together with the session IV.
    uint8_t signed_data[64 + 16];
    std::memcpy(signed_data, data, 64);
    std::memcpy(signed_data + 64, unsecure_iv_.data(), 16);
    if (!crypto::ecdsaVerify(kVerifyKeyK2, signed_data, sizeof(signed_data), data + 64)) return fail();
    std::memcpy(peer_pub_.data(), data, 64);

    uint8_t my_pub[64];
    const bool keys = fixed_local_key_ ? crypto::publicFromPrivate(local_priv_.data(), my_pub)
                                       : crypto::generateKeyPair(local_priv_.data(), my_pub);
    if (!keys) return fail();
    uint8_t to_sign[64 + 16];
    std::memcpy(to_sign, my_pub, 64);
    std::memcpy(to_sign + 64, unsecure_iv_.data(), 16);
    uint8_t body[2 + 64 + 64] = {0x05, 0x80};
    std::memcpy(body + 2, my_pub, 64);
    if (!crypto::ecdsaSign(kSigningKeyL1, to_sign, sizeof(to_sign), body + 66)) return fail();
    uint8_t kex[sizeof(body) + 4];
    const std::size_t kex_len = buildKex(body, sizeof(body), kex);
    if (!encryptInto(kex, kex_len, unsecure_key_.data(), 16, nullptr)) return fail();
    phase_ = Phase::kWaitAccepted;
    return Event::kWrite;
  }
  if (type == kPubkeyAccepted && phase_ == Phase::kWaitAccepted) {
    if (data_len != 1 || data[0] != 0) return fail();
    if (!crypto::ecdh(local_priv_.data(), peer_pub_.data(), secure_key_.data())) return fail();
    phase_ = Phase::kReady;
    return Event::kReady;
  }
  return Event::kNone;
}

bool Session::decryptFrame(const uint8_t* f, std::size_t len, uint8_t* out, std::size_t& out_len) {
  const std::size_t data_len = (static_cast<std::size_t>(f[0]) << 8) | f[1];
  uint8_t iv[16];
  const uint8_t* cipher = nullptr;
  const uint8_t* key = nullptr;
  std::size_t key_len = 0;
  if (phase_ == Phase::kReady) {
    if (!crypto::md5(f + 2, 4, iv)) return false;
    cipher = f + 6;
    key = secure_key_.data();
    key_len = 32;
  } else {
    std::memcpy(iv, unsecure_iv_.data(), 16);
    cipher = f + 2;
    key = unsecure_key_.data();
    key_len = 16;
  }
  const std::size_t cipher_len = len - static_cast<std::size_t>(cipher - f);
  if (data_len > cipher_len || !crypto::aesCbc(false, key, key_len, iv, cipher, cipher_len, out)) return false;
  out_len = data_len;
  return true;
}

bool Session::encryptInto(const uint8_t* plain, std::size_t len, const uint8_t* key, std::size_t key_len,
                          const uint8_t* seed) {
  const bool secure = key_len == 32;
  const std::size_t header = secure ? 6 : 2;
  const std::size_t body = padded(len);
  if (header + body > tx_.size()) return false;
  tx_[0] = static_cast<uint8_t>(len >> 8);
  tx_[1] = static_cast<uint8_t>(len);
  uint8_t iv[16];
  if (secure) {
    uint8_t s[4];
    if (seed != nullptr) {
      std::memcpy(s, seed, 4);
    } else if (!crypto::random(s, 4)) {
      return false;
    }
    std::memcpy(tx_.data() + 2, s, 4);
    if (!crypto::md5(s, 4, iv)) return false;
  } else {
    std::memcpy(iv, unsecure_iv_.data(), 16);
  }
  uint8_t padded_plain[kMaxFrame] = {};
  std::memcpy(padded_plain, plain, len);
  if (!crypto::aesCbc(true, key, key_len, iv, padded_plain, body, tx_.data() + header)) return false;
  tx_len_ = header + body;
  return true;
}

bool Session::buildCommand(const uint8_t* plain, std::size_t len, const uint8_t* seed) {
  if (phase_ != Phase::kReady) return false;
  return encryptInto(plain, len, secure_key_.data(), 32, seed);
}

}  // namespace fsense::bluetti
