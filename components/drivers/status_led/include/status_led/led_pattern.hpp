#pragma once

// LED blink patterns as a pure function of time. Host-tested.

#include <cstdint>

namespace fsense::drivers {

enum class LedPattern : uint8_t {
  kOff = 0,
  kOn,           // BLE client connected
  kAdvertising,  // 100 ms flash every 2 s
  kPairing,      // 250/250 ms blink while the pairing window is open
  kError,        // three quick flashes every 2 s (e.g. scale not calibrated)
};

bool ledLevel(LedPattern pattern, uint32_t elapsed_ms);

}  // namespace fsense::drivers
