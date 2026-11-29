#include "protocol/power_codec.hpp"

namespace fsense::protocol {
namespace {

void put16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}

uint16_t get16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

}  // namespace

PowerBytes encodePower(const PowerPacket& p) {
  PowerBytes b{};
  b[0] = kPowerVersion;
  b[1] = p.soc;
  put16(&b[2], p.ac_in_w);
  put16(&b[4], p.dc_in_w);
  put16(&b[6], p.ac_out_w);
  put16(&b[8], p.dc_out_w);
  put16(&b[10], p.grid_v_x10);
  put16(&b[12], p.runtime_min);
  b[14] = p.flags;
  b[15] = p.age_min;
  return b;
}

bool decodePower(const uint8_t* d, std::size_t len, PowerPacket& out) {
  if (d == nullptr || len < kPowerSize || d[0] != kPowerVersion) return false;
  out.soc = d[1];
  out.ac_in_w = get16(d + 2);
  out.dc_in_w = get16(d + 4);
  out.ac_out_w = get16(d + 6);
  out.dc_out_w = get16(d + 8);
  out.grid_v_x10 = get16(d + 10);
  out.runtime_min = get16(d + 12);
  out.flags = d[14];
  out.age_min = d[15];
  return true;
}

HistoryRecord powerToHistory(const PowerPacket& p, uint32_t ts) {
  HistoryRecord r;
  r.ts = ts;
  r.spool_id = static_cast<uint32_t>(p.soc) | (static_cast<uint32_t>(p.flags) << 8) |
               (static_cast<uint32_t>(p.runtime_min) << 16);
  r.gross_g = static_cast<float>(p.grid_v_x10) / 10.0F;
  r.remaining_g = static_cast<int16_t>(p.ac_out_w > 32767 ? 32767 : p.ac_out_w);
  r.temp_c_x100 = static_cast<int16_t>(p.dc_out_w > 32767 ? 32767 : p.dc_out_w);
  r.humidity_x100 = p.ac_in_w;
  r.pressure_hpa_x10 = p.dc_in_w;
  r.flags = history_flags::kPowerRecord;
  return r;
}

bool historyToPower(const HistoryRecord& r, PowerPacket& out) {
  if ((r.flags & history_flags::kPowerRecord) == 0) return false;
  out.soc = static_cast<uint8_t>(r.spool_id & 0xFF);
  out.flags = static_cast<uint8_t>((r.spool_id >> 8) & 0xFF);
  out.runtime_min = static_cast<uint16_t>(r.spool_id >> 16);
  out.grid_v_x10 = static_cast<uint16_t>(r.gross_g * 10.0F + 0.5F);
  out.ac_out_w = static_cast<uint16_t>(r.remaining_g < 0 ? 0 : r.remaining_g);
  out.dc_out_w = static_cast<uint16_t>(r.temp_c_x100 < 0 ? 0 : r.temp_c_x100);
  out.ac_in_w = r.humidity_x100;
  out.dc_in_w = r.pressure_hpa_x10;
  out.age_min = 0;
  return true;
}

}  // namespace fsense::protocol
