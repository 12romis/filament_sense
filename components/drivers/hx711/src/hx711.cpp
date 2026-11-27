#include "hx711/hx711.hpp"

#include "esp_rom_sys.h"
#include "freertos/task.h"

namespace fsense::drivers {
namespace {

constexpr int32_t kSaturatedHigh = 0x7FFFFF;
constexpr int32_t kSaturatedLow = -0x800000;

}  // namespace

esp_err_t Hx711::init(gpio_num_t dout, gpio_num_t sck, Hx711Gain gain) {
  dout_ = dout;
  sck_ = sck;
  gain_ = gain;

  gpio_config_t in{};
  in.pin_bit_mask = 1ULL << dout;
  in.mode = GPIO_MODE_INPUT;
  in.pull_up_en = GPIO_PULLUP_ENABLE;  // unplugged HX711 then reads as "not ready", not as random data
  in.pull_down_en = GPIO_PULLDOWN_DISABLE;
  in.intr_type = GPIO_INTR_DISABLE;
  esp_err_t err = gpio_config(&in);
  if (err != ESP_OK) return err;

  gpio_config_t out{};
  out.pin_bit_mask = 1ULL << sck;
  out.mode = GPIO_MODE_OUTPUT;
  out.pull_up_en = GPIO_PULLUP_DISABLE;
  out.pull_down_en = GPIO_PULLDOWN_DISABLE;
  out.intr_type = GPIO_INTR_DISABLE;
  err = gpio_config(&out);
  if (err != ESP_OK) return err;

  gpio_set_level(sck_, 0);  // SCK low = powered up
  return ESP_OK;
}

bool Hx711::isReady() const { return gpio_get_level(dout_) == 0; }

esp_err_t Hx711::read(int32_t& out_raw, uint32_t timeout_ms) {
  const TickType_t start = xTaskGetTickCount();
  while (!isReady()) {
    if ((xTaskGetTickCount() - start) >= pdMS_TO_TICKS(timeout_ms)) {
      return ESP_ERR_TIMEOUT;
    }
    vTaskDelay(1);
  }

  uint32_t value = 0;
  const int extra_pulses = static_cast<int>(gain_);
  // SCK high longer than 60 us powers the chip down, so the whole frame must not be preempted.
  portENTER_CRITICAL(&mux_);
  for (int i = 0; i < 24; ++i) {
    gpio_set_level(sck_, 1);
    esp_rom_delay_us(1);
    value = (value << 1) | static_cast<uint32_t>(gpio_get_level(dout_));
    gpio_set_level(sck_, 0);
    esp_rom_delay_us(1);
  }
  for (int i = 0; i < extra_pulses; ++i) {
    gpio_set_level(sck_, 1);
    esp_rom_delay_us(1);
    gpio_set_level(sck_, 0);
    esp_rom_delay_us(1);
  }
  portEXIT_CRITICAL(&mux_);

  int32_t signed_value = static_cast<int32_t>(value << 8) >> 8;  // sign-extend 24 -> 32 bits
  if (signed_value == kSaturatedHigh || signed_value == kSaturatedLow) {
    return ESP_ERR_INVALID_RESPONSE;
  }
  out_raw = signed_value;
  return ESP_OK;
}

void Hx711::powerDown() {
  gpio_set_level(sck_, 0);
  gpio_set_level(sck_, 1);
  esp_rom_delay_us(70);
}

void Hx711::powerUp() { gpio_set_level(sck_, 0); }

}  // namespace fsense::drivers
