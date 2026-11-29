#pragma once

// HISTORY record, contract v2 §7 (24 bytes, little-endian).
// On flash the two reserved bytes at offset 22 hold a CRC-16 of bytes 0..21 so that a record
// torn by a power cut is recognised; on the wire they are sent as 0.

#include <cstddef>
#include <cstdint>

namespace fsense::protocol {

inline constexpr std::size_t kHistoryRecordSize = 24;
inline constexpr int16_t kHistoryNone = INT16_MIN;

namespace history_flags {
inline constexpr uint8_t kWeightStable = 1U << 0;
inline constexpr uint8_t kDuringPrint = 1U << 1;
inline constexpr uint8_t kEnvValid = 1U << 2;
inline constexpr uint8_t kPrinterRunning = 1U << 3;
// F8: a power station record (see power_codec.hpp), not a weight/environment one.
// history_sync sends these only with kind "power".
inline constexpr uint8_t kPowerRecord = 1U << 7;
}  // namespace history_flags

struct HistoryRecord {
  uint32_t ts = 0;
  uint32_t spool_id = 0;
  float gross_g = 0.0F;
  int16_t remaining_g = kHistoryNone;
  int16_t temp_c_x100 = kHistoryNone;
  uint16_t humidity_x100 = 0;
  uint16_t pressure_hpa_x10 = 0;
  uint8_t flags = 0;
};

uint16_t crc16(const uint8_t* data, std::size_t len);

// with_crc: flash format (CRC in bytes 22..23); otherwise wire format (zeros).
void encodeHistory(const HistoryRecord& r, uint8_t out[kHistoryRecordSize], bool with_crc);

// check_crc: reject torn/corrupted flash records.
bool decodeHistory(const uint8_t in[kHistoryRecordSize], HistoryRecord& out, bool check_crc);

// Frame header of the HISTORY characteristic.
inline constexpr std::size_t kHistoryFrameHeader = 4;
inline constexpr uint8_t kHistoryFrameData = 1;
inline constexpr uint8_t kHistoryFrameEnd = 2;

}  // namespace fsense::protocol
