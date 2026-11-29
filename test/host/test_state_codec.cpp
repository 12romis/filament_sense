#include <gtest/gtest.h>

#include <cmath>
#include <cstring>

#include "protocol/power_codec.hpp"
#include "protocol/state_codec.hpp"

using namespace fsense::protocol;

namespace {

uint32_t readU32(const StateBytes& b, std::size_t off) {
  return static_cast<uint32_t>(b[off]) | (static_cast<uint32_t>(b[off + 1]) << 8) |
         (static_cast<uint32_t>(b[off + 2]) << 16) | (static_cast<uint32_t>(b[off + 3]) << 24);
}

float readF32(const StateBytes& b, std::size_t off) {
  const uint32_t bits = readU32(b, off);
  float v;
  std::memcpy(&v, &bits, sizeof(v));
  return v;
}

StatePacket sample() {
  StatePacket s;
  s.spool_state = SpoolState::kActive;
  s.flags = state_flags::kWeightValid | state_flags::kWeightStable | state_flags::kTimeSynced;
  s.gross_g = 1043.5F;
  s.remaining_g = 800.0F;
  s.consumed_g = 200.0F;
  s.remaining_tol_g = 30;
  s.spool_id = 0xA1B2C3D4;
  s.baseline_ts = 1795000000;
  s.temp_c_x100 = -1250;
  s.humidity_x100 = 4321;
  s.pressure_hpa_x10 = 10132;
  s.printer_state = PrinterState::kRunning;
  s.printer_cmd_state = PrinterCmdState::kHeating;
  s.device_ts = 1795003600;
  s.uptime_s = 3600;
  return s;
}

}  // namespace

TEST(StateCodec, SizeMatchesContract) {
  EXPECT_EQ(encodeState(StatePacket{}).size(), 44U);
}

TEST(StateCodec, FieldOffsetsMatchContract) {
  const StateBytes b = encodeState(sample());
  EXPECT_EQ(b[0], 1);                                   // version
  EXPECT_EQ(b[1], 1);                                   // spool_state ACTIVE
  EXPECT_EQ(b[2], 0x43);                                // flags low byte: bits 0,1,6
  EXPECT_EQ(b[3], 0x00);
  EXPECT_FLOAT_EQ(readF32(b, 4), 1043.5F);              // gross_g
  EXPECT_FLOAT_EQ(readF32(b, 8), 800.0F);               // remaining_g
  EXPECT_EQ(b[16], 30);                                 // remaining_tol_g
  EXPECT_EQ(b[18], 0);                                  // reserved
  EXPECT_EQ(b[19], 0);
  EXPECT_EQ(readU32(b, 20), 0xA1B2C3D4U);               // spool_id
  EXPECT_EQ(b[20], 0xD4);                               // little-endian
  EXPECT_EQ(readU32(b, 24), 1795000000U);               // baseline_ts
  EXPECT_EQ(static_cast<int16_t>(b[28] | (b[29] << 8)), -1250);
  EXPECT_EQ(b[34], 3);                                  // printer RUNNING
  EXPECT_EQ(b[35], 1);                                  // HEATING
  EXPECT_EQ(readU32(b, 36), 1795003600U);
  EXPECT_EQ(readU32(b, 40), 3600U);
}

TEST(StateCodec, RoundTrip) {
  const StatePacket in = sample();
  const StateBytes b = encodeState(in);
  StatePacket out;
  ASSERT_TRUE(decodeState(b.data(), b.size(), out));
  EXPECT_EQ(out.spool_state, in.spool_state);
  EXPECT_EQ(out.flags, in.flags);
  EXPECT_FLOAT_EQ(out.gross_g, in.gross_g);
  EXPECT_EQ(out.spool_id, in.spool_id);
  EXPECT_EQ(out.temp_c_x100, in.temp_c_x100);
  EXPECT_EQ(out.pressure_hpa_x10, in.pressure_hpa_x10);
  EXPECT_EQ(out.printer_cmd_state, in.printer_cmd_state);
  EXPECT_EQ(out.uptime_s, in.uptime_s);
}

TEST(StateCodec, NanMeansInvalid) {
  StatePacket s;
  s.gross_g = std::nanf("");
  StatePacket out;
  const StateBytes b = encodeState(s);
  ASSERT_TRUE(decodeState(b.data(), b.size(), out));
  EXPECT_TRUE(std::isnan(out.gross_g));
  EXPECT_EQ(out.temp_c_x100, kTempUnknown);
}

TEST(StateCodec, RejectsWrongLengthOrVersion) {
  StateBytes b = encodeState(sample());
  StatePacket out;
  EXPECT_FALSE(decodeState(b.data(), b.size() - 1, out));
  EXPECT_FALSE(decodeState(nullptr, b.size(), out));
  b[0] = 2;
  EXPECT_FALSE(decodeState(b.data(), b.size(), out));
}


TEST(PowerCodec, RoundTripAndLayout) {
  PowerPacket p;
  p.soc = 61;
  p.ac_in_w = 316;
  p.ac_out_w = 583;
  p.dc_out_w = 18;
  p.grid_v_x10 = 2113;
  p.runtime_min = 280;
  p.flags = power_flags::kGrid | power_flags::kAcOn | power_flags::kFresh;
  p.age_min = 1;
  const PowerBytes b = encodePower(p);
  EXPECT_EQ(b[0], kPowerVersion);
  EXPECT_EQ(b[1], 61);
  EXPECT_EQ(b[2], 316 & 0xFF);
  EXPECT_EQ(b[3], 316 >> 8);
  EXPECT_EQ(b[10], 2113 & 0xFF);
  PowerPacket d;
  ASSERT_TRUE(decodePower(b.data(), b.size(), d));
  EXPECT_EQ(d.ac_out_w, 583);
  EXPECT_EQ(d.grid_v_x10, 2113);
  EXPECT_EQ(d.runtime_min, 280);
  EXPECT_EQ(d.flags, p.flags);
  EXPECT_FALSE(decodePower(b.data(), 15, d));
}

TEST(PowerCodec, HistoryRecordRoundTripThroughFlashFormat) {
  PowerPacket p;
  p.soc = 57;
  p.ac_in_w = 321;
  p.ac_out_w = 11;
  p.dc_out_w = 18;
  p.grid_v_x10 = 2040;
  p.runtime_min = 600;
  p.flags = power_flags::kGrid | power_flags::kCharging;
  const HistoryRecord r = powerToHistory(p, 1795000000);
  uint8_t bytes[kHistoryRecordSize];
  encodeHistory(r, bytes, true);
  HistoryRecord back;
  ASSERT_TRUE(decodeHistory(bytes, back, true));
  EXPECT_NE(back.flags & history_flags::kPowerRecord, 0);
  PowerPacket d;
  ASSERT_TRUE(historyToPower(back, d));
  EXPECT_EQ(d.soc, 57);
  EXPECT_EQ(d.ac_in_w, 321);
  EXPECT_EQ(d.ac_out_w, 11);
  EXPECT_EQ(d.dc_out_w, 18);
  EXPECT_EQ(d.grid_v_x10, 2040);
  EXPECT_EQ(d.runtime_min, 600);
  EXPECT_EQ(d.flags, p.flags);
  HistoryRecord env;
  EXPECT_FALSE(historyToPower(env, d));
}
