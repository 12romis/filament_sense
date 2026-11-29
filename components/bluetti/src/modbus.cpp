#include "bluetti/modbus.hpp"

namespace fsense::bluetti {

uint16_t modbusCrc(const uint8_t* data, std::size_t len) {
  uint16_t crc = 0xFFFF;
  for (std::size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1U) != 0 ? static_cast<uint16_t>((crc >> 1) ^ 0xA001U) : static_cast<uint16_t>(crc >> 1);
    }
  }
  return crc;
}

void buildReadRequest(uint16_t address, uint16_t count, uint8_t out[kReadRequestSize]) {
  out[0] = kModbusAddress;
  out[1] = kReadHolding;
  out[2] = static_cast<uint8_t>(address >> 8);
  out[3] = static_cast<uint8_t>(address);
  out[4] = static_cast<uint8_t>(count >> 8);
  out[5] = static_cast<uint8_t>(count);
  const uint16_t crc = modbusCrc(out, 6);
  out[6] = static_cast<uint8_t>(crc);
  out[7] = static_cast<uint8_t>(crc >> 8);
}

ModbusResult parseReadResponse(const uint8_t* frame, std::size_t len, uint16_t count, uint16_t* words) {
  if (len < 5) return ModbusResult::kTooShort;
  const uint16_t crc = modbusCrc(frame, len - 2);
  if (frame[len - 2] != static_cast<uint8_t>(crc) || frame[len - 1] != static_cast<uint8_t>(crc >> 8)) {
    return ModbusResult::kBadCrc;
  }
  if (frame[0] != kModbusAddress) return ModbusResult::kUnexpected;
  if (frame[1] == (kReadHolding | 0x80U)) return ModbusResult::kException;
  if (frame[1] != kReadHolding || frame[2] != count * 2U || len != 5U + count * 2U) {
    return ModbusResult::kUnexpected;
  }
  for (uint16_t i = 0; i < count; ++i) {
    words[i] = static_cast<uint16_t>((frame[3 + 2 * i] << 8) | frame[4 + 2 * i]);
  }
  return ModbusResult::kOk;
}

}  // namespace fsense::bluetti
