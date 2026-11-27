#pragma once

// Sensor task (refactor plan §1.3): HX711 at its native 10 SPS through the domain
// ScaleFilter, BME280 once a minute, buttons and status LED every 10 ms.
// F1 exposes a mutex-protected snapshot; F3 adds events towards app_core.

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "buttons/buttons.hpp"
#include "domain/calibration.hpp"
#include "domain/scale_filter.hpp"
#include "driver/gpio.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "status_led/led_pattern.hpp"

namespace fsense::services {

struct SensorPins {
  gpio_num_t hx711_dout = GPIO_NUM_NC;
  gpio_num_t hx711_sck = GPIO_NUM_NC;
  gpio_num_t i2c_sda = GPIO_NUM_NC;
  gpio_num_t i2c_scl = GPIO_NUM_NC;
  uint8_t bme280_address = 0x76;
  std::array<gpio_num_t, drivers::Buttons::kMaxButtons> buttons{};
  std::size_t button_count = 0;
  gpio_num_t led = GPIO_NUM_NC;
};

struct SensorSnapshot {
  // HX711
  bool hx711_ok = false;         // a conversion arrived within the last second
  uint32_t samples = 0;
  uint32_t read_errors = 0;
  int32_t raw_last = 0;
  int32_t raw_mean = 0;          // mean of the last kRawWindow samples (~2 s)
  int32_t raw_spread = 0;        // max - min over the same window
  uint8_t raw_count = 0;
  // Weight
  bool calibrated = false;
  bool weight_valid = false;
  float filtered_g = 0.0F;
  bool stable = false;
  float stable_g = 0.0F;
  // Environment
  bool env_ok = false;
  float temp_c = 0.0F;
  float humidity_pct = 0.0F;
  float pressure_hpa = 0.0F;
  uint32_t env_age_ms = 0;
  // Task health
  uint32_t stack_free_bytes = 0;
};

class SensorService {
 public:
  using ButtonCallback = void (*)(std::size_t index, drivers::ButtonEvent event, void* ctx);
  using WeightCallback = void (*)(float stable_g, uint32_t now_ms, void* ctx);
  using EnvCallback = void (*)(float temp_c, float humidity_pct, float pressure_hpa, void* ctx);

  static constexpr std::size_t kRawWindow = 20;

  esp_err_t start(const SensorPins& pins, const domain::Calibration& calibration,
                  const domain::ScaleFilterConfig& filter_config);

  SensorSnapshot snapshot() const;

  // Applied by the sensor task on its next cycle; resets the weight filter.
  void setCalibration(const domain::Calibration& calibration);

  // Invoked from the sensor task; keep it short and non-blocking.
  void setButtonCallback(ButtonCallback cb, void* ctx);

  // Stable weight to publish (ScaleFilter decision) and each BME280 reading; sensor task context.
  void setEventCallbacks(WeightCallback on_weight, EnvCallback on_env, void* ctx);

  void setLedPattern(drivers::LedPattern pattern) { led_pattern_.store(pattern); }
  void pulseLed() { led_pulse_.store(true); }

 private:
  static void taskEntry(void* arg);
  void run();

  SensorPins pins_{};
  domain::ScaleFilterConfig filter_config_{};

  mutable SemaphoreHandle_t mutex_ = nullptr;
  StaticSemaphore_t mutex_buf_{};
  SensorSnapshot snapshot_{};
  domain::Calibration pending_calibration_{};
  bool calibration_pending_ = false;

  ButtonCallback button_cb_ = nullptr;
  void* button_ctx_ = nullptr;
  WeightCallback weight_cb_ = nullptr;
  EnvCallback env_cb_ = nullptr;
  void* event_ctx_ = nullptr;
  std::atomic<drivers::LedPattern> led_pattern_{drivers::LedPattern::kAdvertising};
  std::atomic<bool> led_pulse_{false};

  static constexpr uint32_t kStackBytes = 4096;
  StaticTask_t task_buf_{};
  StackType_t stack_[kStackBytes]{};
  TaskHandle_t task_ = nullptr;
};

}  // namespace fsense::services
