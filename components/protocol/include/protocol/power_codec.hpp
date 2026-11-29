#pragma once

// POWER characteristic (contract v2 §3a, F8): BLUETTI station snapshot, explicit little-endian.

#include <array>
#include <cstddef>
#include <cstdint>

#include "protocol/history_record.hpp"

namespace fsense::protocol {

inline constexpr uint8_t kPowerVersion = 1;
inline constexpr std::size_t kPowerSize = 16;

namespace power_flags {
inline constexpr uint8_t kGrid = 1U << 0;       // grid voltage present
inline constexpr uint8_t kCharging = 1U << 1;   // input > output
inline constexpr uint8_t kAcOn = 1U << 2;       // AC output switched on
inline constexpr uint8_t kDcOn = 1U << 3;       // DC output switched on
inline constexpr uint8_t kOnBattery = 1U << 4;  // outage confirmed (after the delay)
inline constexpr uint8_t kFresh = 1U << 5;      // last poll succeeded recently
inline constexpr uint8_t kEnabled = 1U << 6;    // bluetti.enabled
}  // namespace power_flags

struct PowerPacket {
  uint8_t soc = 0;
  uint16_t ac_in_w = 0;
  uint16_t dc_in_w = 0;
  uint16_t ac_out_w = 0;
  uint16_t dc_out_w = 0;
  uint16_t grid_v_x10 = 0;
  uint16_t runtime_min = 0;  // on battery at the smoothed load; 0 = unknown
  uint8_t flags = 0;
  uint8_t age_min = 0;       // minutes since the reading, capped at 255
};

using PowerBytes = std::array<uint8_t, kPowerSize>;

PowerBytes encodePower(const PowerPacket& p);
bool decodePower(const uint8_t* data, std::size_t len, PowerPacket& out);

// Power history in the regular 24-byte HISTORY record (flags has history_flags::kPowerRecord):
//   spool_id = soc | power flags << 8 | runtime_min << 16, gross_g = grid volts,
//   remaining_g = ac_out_w, temp_c_x100 = dc_out_w, humidity_x100 = ac_in_w, pressure_hpa_x10 = dc_in_w.
HistoryRecord powerToHistory(const PowerPacket& p, uint32_t ts);
bool historyToPower(const HistoryRecord& r, PowerPacket& out);

}  // namespace fsense::protocol
