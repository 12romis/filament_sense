#include "protocol/evt_frame.hpp"

#include <cstdio>
#include <cstring>

namespace fsense::protocol {

std::size_t evtFrameCount(std::size_t message_len, std::size_t notify_payload) {
  if (notify_payload <= kEvtHeader) return 0;
  const std::size_t chunk = notify_payload - kEvtHeader;
  return message_len == 0 ? 1 : (message_len + chunk - 1) / chunk;
}

std::size_t evtFrame(const char* message, std::size_t message_len, uint8_t msg_id, std::size_t index,
                     std::size_t notify_payload, uint8_t* out) {
  const std::size_t count = evtFrameCount(message_len, notify_payload);
  if (count == 0 || index >= count) return 0;
  const std::size_t chunk = notify_payload - kEvtHeader;
  const std::size_t offset = index * chunk;
  const std::size_t n = (message_len - offset) < chunk ? (message_len - offset) : chunk;
  out[0] = (index + 1 < count) ? kEvtMore : 0;
  out[1] = msg_id;
  std::memcpy(out + kEvtHeader, message + offset, n);
  return n + kEvtHeader;
}

bool EvtReassembler::push(const uint8_t* frame, std::size_t len) {
  if (frame == nullptr || len < kEvtHeader) return false;
  const bool more = (frame[0] & kEvtMore) != 0;
  if (frame[1] != msg_id_) {  // a new message starts
    msg_id_ = frame[1];
    len_ = 0;
    overflow_ = false;
  }
  const std::size_t n = len - kEvtHeader;
  if (len_ + n > kEvtMaxMessage) {
    overflow_ = true;
  } else if (!overflow_) {
    std::memcpy(buf_ + len_, frame + kEvtHeader, n);
    len_ += n;
  }
  if (more) return false;
  msg_id_ = -1;
  if (overflow_) return false;
  buf_[len_] = '\0';
  return true;
}

bool jsonEscape(const char* in, char* out, std::size_t cap) {
  if (cap == 0) return false;
  std::size_t o = 0;
  for (const char* p = in != nullptr ? in : ""; *p != '\0'; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    char esc[8] = {};
    std::size_t n = 0;
    switch (c) {
      case '"': n = 2; esc[0] = '\\'; esc[1] = '"'; break;
      case '\\': n = 2; esc[0] = '\\'; esc[1] = '\\'; break;
      case '\n': n = 2; esc[0] = '\\'; esc[1] = 'n'; break;
      case '\r': n = 2; esc[0] = '\\'; esc[1] = 'r'; break;
      case '\t': n = 2; esc[0] = '\\'; esc[1] = 't'; break;
      default:
        if (c < 0x20) {
          n = static_cast<std::size_t>(std::snprintf(esc, sizeof(esc), "\\u%04x", c));
        } else {
          esc[0] = static_cast<char>(c);  // UTF-8 bytes pass through
          n = 1;
        }
    }
    if (o + n >= cap) {
      out[0] = '\0';
      return false;
    }
    std::memcpy(out + o, esc, n);
    o += n;
  }
  out[o] = '\0';
  return true;
}

}  // namespace fsense::protocol
