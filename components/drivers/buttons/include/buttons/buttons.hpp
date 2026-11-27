#pragma once

// Active-low buttons with internal pull-ups, polled from the sensor task.

#include <array>
#include <cstddef>
#include <cstdint>

#include "buttons/button_logic.hpp"
#include "driver/gpio.h"
#include "esp_err.h"

namespace fsense::drivers {

class Buttons {
 public:
  static constexpr std::size_t kMaxButtons = 4;
  using Events = std::array<ButtonEvent, kMaxButtons>;

  esp_err_t init(const gpio_num_t* pins, std::size_t count, const ButtonTiming& timing = {});
  Events poll(uint32_t now_ms);
  std::size_t count() const { return count_; }

 private:
  std::array<gpio_num_t, kMaxButtons> pins_{};
  std::array<ButtonLogic, kMaxButtons> logic_{};
  std::size_t count_ = 0;
};

}  // namespace fsense::drivers
