#include "protocol/state_codec.hpp"

#include <cstring>

namespace fsense::protocol {
namespace {

void putU16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}

void putU32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

void putF32(uint8_t* p, float v) {
  uint32_t bits = 0;
  std::memcpy(&bits, &v, sizeof(bits));
  putU32(p, bits);
}

uint16_t getU16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

uint32_t getU32(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(p[i]) << (8 * i);
  return v;
}

float getF32(const uint8_t* p) {
  const uint32_t bits = getU32(p);
  float v = 0.0F;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
}

}  // namespace

StateBytes encodeState(const StatePacket& s) {
  StateBytes b{};
  b[0] = kStateVersion;
  b[1] = static_cast<uint8_t>(s.spool_state);
  putU16(&b[2], s.flags);
  putF32(&b[4], s.gross_g);
  putF32(&b[8], s.remaining_g);
  putF32(&b[12], s.consumed_g);
  putU16(&b[16], s.remaining_tol_g);
  putU16(&b[18], 0);  // reserved
  putU32(&b[20], s.spool_id);
  putU32(&b[24], s.baseline_ts);
  putU16(&b[28], static_cast<uint16_t>(s.temp_c_x100));
  putU16(&b[30], s.humidity_x100);
  putU16(&b[32], s.pressure_hpa_x10);
  b[34] = static_cast<uint8_t>(s.printer_state);
  b[35] = static_cast<uint8_t>(s.printer_cmd_state);
  putU32(&b[36], s.device_ts);
  putU32(&b[40], s.uptime_s);
  return b;
}

bool decodeState(const uint8_t* d, std::size_t len, StatePacket& out) {
  if (d == nullptr || len != kStateSize || d[0] != kStateVersion) {
    return false;
  }
  out.spool_state = static_cast<SpoolState>(d[1]);
  out.flags = getU16(&d[2]);
  out.gross_g = getF32(&d[4]);
  out.remaining_g = getF32(&d[8]);
  out.consumed_g = getF32(&d[12]);
  out.remaining_tol_g = getU16(&d[16]);
  out.spool_id = getU32(&d[20]);
  out.baseline_ts = getU32(&d[24]);
  out.temp_c_x100 = static_cast<int16_t>(getU16(&d[28]));
  out.humidity_x100 = getU16(&d[30]);
  out.pressure_hpa_x10 = getU16(&d[32]);
  out.printer_state = static_cast<PrinterState>(d[34]);
  out.printer_cmd_state = static_cast<PrinterCmdState>(d[35]);
  out.device_ts = getU32(&d[36]);
  out.uptime_s = getU32(&d[40]);
  return true;
}

}  // namespace fsense::protocol
