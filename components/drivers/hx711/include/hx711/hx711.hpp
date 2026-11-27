#pragma once

// HX711 24-bit load-cell ADC, GPIO bit-bang (refactor plan §1.1).
// One read keeps interrupts off for ~60 us: 24 data + 1..3 gain pulses at ~1 us each.

#include <cstdint>

#include "driver/gpio.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

namespace fsense::drivers {

enum class Hx711Gain : uint8_t {
  kChannelA128 = 1,  // number of extra clock pulses selecting the next conversion
  kChannelB32 = 2,
  kChannelA64 = 3,
};

class Hx711 {
 public:
  esp_err_t init(gpio_num_t dout, gpio_num_t sck, Hx711Gain gain = Hx711Gain::kChannelA128);

  bool isReady() const;

  // Waits up to timeout_ms (yielding to other tasks) for a conversion, then reads it.
  // ESP_ERR_TIMEOUT when no data; ESP_ERR_INVALID_RESPONSE for a saturated (clipped) value.
  esp_err_t read(int32_t& out_raw, uint32_t timeout_ms);

  void powerDown();
  void powerUp();

 private:
  gpio_num_t dout_ = GPIO_NUM_NC;
  gpio_num_t sck_ = GPIO_NUM_NC;
  Hx711Gain gain_ = Hx711Gain::kChannelA128;
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
};

}  // namespace fsense::drivers
