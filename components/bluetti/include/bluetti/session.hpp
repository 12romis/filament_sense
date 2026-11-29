#pragma once

// BLUETTI IoT V2 encrypted BLE session: handshake, reassembly of notification fragments,
// command encryption. Transport-agnostic: the caller writes tx() to ff02 and feeds ff01
// notifications into onNotify(). Protocol: docs/bluetti-plan.md §0 (from bluetti-bt-lib).

#include <array>
#include <cstddef>
#include <cstdint>

namespace fsense::bluetti {

inline constexpr std::size_t kMaxFrame = 320;  // largest frame: the 128-byte key exchange + headers

class Session {
 public:
  enum class Phase : uint8_t { kWaitChallenge, kWaitPeerKey, kWaitAccepted, kReady, kFailed };
  enum class Event : uint8_t {
    kNone,     // fragment buffered or message ignored
    kWrite,    // handshake reply in tx(): write it
    kReady,    // secure key established: commands can be sent
    kMessage,  // decrypted payload in message()
    kFailed,   // protocol error; reconnect
  };

  void reset();
  // Tests: fixed local ECDH key instead of a random one.
  void useLocalKey(const uint8_t priv[32]);

  Event onNotify(const uint8_t* data, std::size_t len);

  // Encrypts a command into tx(); seed (4 bytes) picks the IV, nullptr = random.
  bool buildCommand(const uint8_t* plain, std::size_t len, const uint8_t* seed = nullptr);

  Phase phase() const { return phase_; }
  const uint8_t* tx() const { return tx_.data(); }
  std::size_t txLen() const { return tx_len_; }
  const uint8_t* message() const { return msg_.data(); }
  std::size_t messageLen() const { return msg_len_; }
  const uint8_t* secureKey() const { return secure_key_.data(); }

 private:
  Event fail();
  Event handlePlain(const uint8_t* data, std::size_t len);
  Event handleDecrypted(const uint8_t* plain, std::size_t len);
  bool decryptFrame(const uint8_t* frame, std::size_t len, uint8_t* out, std::size_t& out_len);
  bool encryptInto(const uint8_t* plain, std::size_t len, const uint8_t* key, std::size_t key_len,
                   const uint8_t* seed);
  std::size_t expectedFrameLen() const;

  Phase phase_ = Phase::kWaitChallenge;
  std::array<uint8_t, 16> unsecure_iv_{};
  std::array<uint8_t, 16> unsecure_key_{};
  std::array<uint8_t, 32> secure_key_{};
  std::array<uint8_t, 64> peer_pub_{};
  std::array<uint8_t, 32> local_priv_{};
  bool fixed_local_key_ = false;

  std::array<uint8_t, kMaxFrame> rx_{};
  std::size_t rx_len_ = 0;
  std::array<uint8_t, kMaxFrame> tx_{};
  std::size_t tx_len_ = 0;
  std::array<uint8_t, kMaxFrame> msg_{};
  std::size_t msg_len_ = 0;
};

}  // namespace fsense::bluetti
