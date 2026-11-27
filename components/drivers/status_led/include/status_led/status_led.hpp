#pragma once

#include <cstdint>

#include "driver/gpio.h"
#include "esp_err.h"
#include "status_led/led_pattern.hpp"

namespace fsense::drivers {

class StatusLed {
 public:
  esp_err_t init(gpio_num_t pin);

  void setPattern(LedPattern pattern, uint32_t now_ms);
  LedPattern pattern() const { return pattern_; }

  // Solid on for duration_ms, then back to the pattern (acknowledges a button or command).
  void pulse(uint32_t now_ms, uint32_t duration_ms = 1000);

  void tick(uint32_t now_ms);

 private:
  gpio_num_t pin_ = GPIO_NUM_NC;
  LedPattern pattern_ = LedPattern::kOff;
  uint32_t pattern_start_ms_ = 0;
  uint32_t pulse_until_ms_ = 0;
  bool pulse_active_ = false;
  int level_ = -1;
};

}  // namespace fsense::drivers
