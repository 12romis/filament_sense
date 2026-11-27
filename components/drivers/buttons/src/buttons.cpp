#include "buttons/buttons.hpp"

namespace fsense::drivers {

esp_err_t Buttons::init(const gpio_num_t* pins, std::size_t count, const ButtonTiming& timing) {
  if (count > kMaxButtons) {
    return ESP_ERR_INVALID_ARG;
  }
  count_ = count;
  for (std::size_t i = 0; i < count; ++i) {
    pins_[i] = pins[i];
    logic_[i] = ButtonLogic(timing);
    gpio_config_t cfg{};
    cfg.pin_bit_mask = 1ULL << pins[i];
    cfg.mode = GPIO_MODE_INPUT;
    cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    const esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
      return err;
    }
  }
  return ESP_OK;
}

Buttons::Events Buttons::poll(uint32_t now_ms) {
  Events events{};
  for (std::size_t i = 0; i < count_; ++i) {
    events[i] = logic_[i].update(gpio_get_level(pins_[i]) == 0, now_ms);
  }
  return events;
}

}  // namespace fsense::drivers
