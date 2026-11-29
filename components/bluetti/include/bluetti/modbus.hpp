#pragma once

// Modbus RTU frames the BLUETTI IoT protocol carries inside its encrypted BLE messages.
// Read holding registers only: 01 03 <addr> <count> <crc16 LE> -> 01 03 <n> <data> <crc16 LE>.

#include <cstddef>
#include <cstdint>

namespace fsense::bluetti {

inline constexpr uint8_t kModbusAddress = 0x01;
inline constexpr uint8_t kReadHolding = 0x03;
inline constexpr std::size_t kReadRequestSize = 8;
inline constexpr std::size_t kMaxReadCount = 32;

uint16_t modbusCrc(const uint8_t* data, std::size_t len);

void buildReadRequest(uint16_t address, uint16_t count, uint8_t out[kReadRequestSize]);

enum class ModbusResult : uint8_t { kOk, kTooShort, kBadCrc, kException, kUnexpected };

// Big-endian 16-bit words of a read response; `count` must match the request.
ModbusResult parseReadResponse(const uint8_t* frame, std::size_t len, uint16_t count, uint16_t* words);

}  // namespace fsense::bluetti
