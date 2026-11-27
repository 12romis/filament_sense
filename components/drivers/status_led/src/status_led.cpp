#include "status_led/status_led.hpp"

namespace fsense::drivers {

esp_err_t StatusLed::init(gpio_num_t pin) {
  pin_ = pin;
  gpio_config_t cfg{};
  cfg.pin_bit_mask = 1ULL << pin;
  cfg.mode = GPIO_MODE_OUTPUT;
  cfg.pull_up_en = GPIO_PULLUP_DISABLE;
  cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
  cfg.intr_type = GPIO_INTR_DISABLE;
  const esp_err_t err = gpio_config(&cfg);
  if (err == ESP_OK) {
    gpio_set_level(pin_, 0);
    level_ = 0;
  }
  return err;
}

void StatusLed::setPattern(LedPattern pattern, uint32_t now_ms) {
  if (pattern == pattern_) {
    return;
  }
  pattern_ = pattern;
  pattern_start_ms_ = now_ms;
}

void StatusLed::pulse(uint32_t now_ms, uint32_t duration_ms) {
  pulse_active_ = true;
  pulse_until_ms_ = now_ms + duration_ms;
}

void StatusLed::tick(uint32_t now_ms) {
  if (pulse_active_ && static_cast<int32_t>(now_ms - pulse_until_ms_) >= 0) {
    pulse_active_ = false;
  }
  const int level = (pulse_active_ || ledLevel(pattern_, now_ms - pattern_start_ms_)) ? 1 : 0;
  if (level != level_) {
    gpio_set_level(pin_, static_cast<uint32_t>(level));
    level_ = level;
  }
}

}  // namespace fsense::drivers
