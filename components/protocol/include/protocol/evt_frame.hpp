#pragma once

// EVT characteristic framing, contract v2 §5.1: [hdr u8][msg_id u8][UTF-8 JSON fragment].
// hdr bit0 = "more fragments follow". Messages up to kMaxMessage bytes.

#include <cstddef>
#include <cstdint>

namespace fsense::protocol {

inline constexpr std::size_t kEvtHeader = 2;
inline constexpr std::size_t kEvtMaxMessage = 2048;
inline constexpr uint8_t kEvtMore = 0x01;

// Number of notifications needed for a message with the given per-notification payload
// (ATT MTU - 3). Returns 0 when the payload cannot hold any data.
std::size_t evtFrameCount(std::size_t message_len, std::size_t notify_payload);

// Writes frame #index into out (capacity >= notify_payload); returns its length.
std::size_t evtFrame(const char* message, std::size_t message_len, uint8_t msg_id, std::size_t index,
                     std::size_t notify_payload, uint8_t* out);

// Receiver side (mirrors the Android client; used in tests and tools).
class EvtReassembler {
 public:
  // Returns true when a complete message is available in message()/length().
  bool push(const uint8_t* frame, std::size_t len);
  const char* message() const { return buf_; }
  std::size_t length() const { return len_; }

 private:
  char buf_[kEvtMaxMessage + 1] = {};
  std::size_t len_ = 0;
  int msg_id_ = -1;
  bool overflow_ = false;
};

// JSON string escaping for values built with snprintf. Returns false when it does not fit.
bool jsonEscape(const char* in, char* out, std::size_t cap);

}  // namespace fsense::protocol
