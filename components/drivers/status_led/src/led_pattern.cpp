#include "status_led/led_pattern.hpp"

namespace fsense::drivers {

bool ledLevel(LedPattern pattern, uint32_t elapsed_ms) {
  switch (pattern) {
    case LedPattern::kOff:
      return false;
    case LedPattern::kOn:
      return true;
    case LedPattern::kAdvertising:
      return (elapsed_ms % 2000) < 100;
    case LedPattern::kPairing:
      return (elapsed_ms % 500) < 250;
    case LedPattern::kError: {
      const uint32_t phase = elapsed_ms % 2000;
      return phase < 900 && (phase % 300) < 150;
    }
  }
  return false;
}

}  // namespace fsense::drivers
