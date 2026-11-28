#include "protocol/history_record.hpp"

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
uint16_t getU16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t getU32(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(p[i]) << (8 * i);
  return v;
}

}  // namespace

uint16_t crc16(const uint8_t* data, std::size_t len) {
  uint16_t crc = 0xFFFF;  // CRC-16/CCITT-FALSE
  for (std::size_t i = 0; i < len; ++i) {
    crc ^= static_cast<uint16_t>(data[i]) << 8;
    for (int b = 0; b < 8; ++b) crc = (crc & 0x8000) != 0 ? static_cast<uint16_t>((crc << 1) ^ 0x1021) : static_cast<uint16_t>(crc << 1);
  }
  return crc;
}

void encodeHistory(const HistoryRecord& r, uint8_t out[kHistoryRecordSize], bool with_crc) {
  putU32(&out[0], r.ts);
  putU32(&out[4], r.spool_id);
  uint32_t bits = 0;
  std::memcpy(&bits, &r.gross_g, sizeof(bits));
  putU32(&out[8], bits);
  putU16(&out[12], static_cast<uint16_t>(r.remaining_g));
  putU16(&out[14], static_cast<uint16_t>(r.temp_c_x100));
  putU16(&out[16], r.humidity_x100);
  putU16(&out[18], r.pressure_hpa_x10);
  out[20] = r.flags;
  out[21] = 0;
  putU16(&out[22], with_crc ? crc16(out, 22) : 0);
}

bool decodeHistory(const uint8_t in[kHistoryRecordSize], HistoryRecord& out, bool check_crc) {
  if (check_crc && getU16(&in[22]) != crc16(in, 22)) return false;
  out.ts = getU32(&in[0]);
  out.spool_id = getU32(&in[4]);
  const uint32_t bits = getU32(&in[8]);
  std::memcpy(&out.gross_g, &bits, sizeof(bits));
  out.remaining_g = static_cast<int16_t>(getU16(&in[12]));
  out.temp_c_x100 = static_cast<int16_t>(getU16(&in[14]));
  out.humidity_x100 = getU16(&in[16]);
  out.pressure_hpa_x10 = getU16(&in[18]);
  out.flags = in[20];
  return true;
}

}  // namespace fsense::protocol
