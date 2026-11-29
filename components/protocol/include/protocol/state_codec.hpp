#pragma once

// STATE characteristic, contract v2 §3. Explicit little-endian layout,
// independent of host endianness and struct padding.

#include <array>
#include <cstddef>
#include <cstdint>

namespace fsense::protocol {

inline constexpr uint8_t kStateVersion = 1;
inline constexpr std::size_t kStateSize = 44;

enum class SpoolState : uint8_t { kNone = 0, kActive, kRemoved, kSuspectNew, kFinished };

enum class PrinterState : uint8_t {
  kUnknown = 0, kIdle, kPrepare, kRunning, kPause, kFinish, kFailed, kOffline
};

enum class PrinterCmdState : uint8_t { kIdle = 0, kHeating, kWaitingReprint };

namespace state_flags {
inline constexpr uint16_t kWeightValid     = 1U << 0;
inline constexpr uint16_t kWeightStable    = 1U << 1;
inline constexpr uint16_t kDuringPrint     = 1U << 2;
inline constexpr uint16_t kEnvValid        = 1U << 3;
inline constexpr uint16_t kWifiUp          = 1U << 4;
inline constexpr uint16_t kPrinterLink     = 1U << 5;
inline constexpr uint16_t kTimeSynced      = 1U << 6;
inline constexpr uint16_t kCalibrated      = 1U << 7;
inline constexpr uint16_t kFilamentKnown   = 1U << 8;
inline constexpr uint16_t kFilamentPresent = 1U << 9;
inline constexpr uint16_t kPairingWindow   = 1U << 10;
inline constexpr uint16_t kConfigIncomplete= 1U << 11;
inline constexpr uint16_t kSpoolPlausible  = 1U << 12;
inline constexpr uint16_t kCloudLink       = 1U << 13;
inline constexpr uint16_t kPowerOnBattery  = 1U << 14;  // F8: outage, station on battery
inline constexpr uint16_t kPowerLink       = 1U << 15;  // F8: fresh station data (see POWER)
}  // namespace state_flags

inline constexpr int16_t kTempUnknown = INT16_MIN;

struct StatePacket {
  SpoolState spool_state = SpoolState::kNone;
  uint16_t flags = 0;
  float gross_g = 0.0F;
  float remaining_g = 0.0F;
  float consumed_g = 0.0F;
  uint16_t remaining_tol_g = 0;
  uint32_t spool_id = 0;
  uint32_t baseline_ts = 0;
  int16_t temp_c_x100 = kTempUnknown;
  uint16_t humidity_x100 = 0;
  uint16_t pressure_hpa_x10 = 0;
  PrinterState printer_state = PrinterState::kUnknown;
  PrinterCmdState printer_cmd_state = PrinterCmdState::kIdle;
  uint32_t device_ts = 0;
  uint32_t uptime_s = 0;
};

using StateBytes = std::array<uint8_t, kStateSize>;

StateBytes encodeState(const StatePacket& packet);

// Returns false on wrong length or unsupported version.
bool decodeState(const uint8_t* data, std::size_t len, StatePacket& out);

}  // namespace fsense::protocol
