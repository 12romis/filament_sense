#include "sensor_service/sensor_service.hpp"

#include <algorithm>

#include "bme280/bme280.hpp"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "hx711/hx711.hpp"
#include "status_led/status_led.hpp"

namespace fsense::services {
namespace {

constexpr const char* kTag = "fs.sensor";
constexpr uint32_t kTickMs = 10;
constexpr uint32_t kEnvPeriodMs = 60000;
constexpr uint32_t kHx711StaleMs = 1000;
constexpr UBaseType_t kPriority = 6;

uint32_t nowMs() { return pdTICKS_TO_MS(xTaskGetTickCount()); }

}  // namespace

esp_err_t SensorService::start(const SensorPins& pins, const domain::Calibration& calibration,
                               const domain::ScaleFilterConfig& filter_config) {
  if (task_ != nullptr) {
    return ESP_ERR_INVALID_STATE;
  }
  pins_ = pins;
  filter_config_ = filter_config;
  mutex_ = xSemaphoreCreateMutexStatic(&mutex_buf_);
  pending_calibration_ = calibration;
  calibration_pending_ = true;

  task_ = xTaskCreateStatic(&SensorService::taskEntry, "sensor", kStackBytes, this, kPriority,
                            stack_, &task_buf_);
  return task_ != nullptr ? ESP_OK : ESP_FAIL;
}

SensorSnapshot SensorService::snapshot() const {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const SensorSnapshot copy = snapshot_;
  xSemaphoreGive(mutex_);
  return copy;
}

void SensorService::setCalibration(const domain::Calibration& calibration) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  pending_calibration_ = calibration;
  calibration_pending_ = true;
  xSemaphoreGive(mutex_);
}

void SensorService::setButtonCallback(ButtonCallback cb, void* ctx) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  button_cb_ = cb;
  button_ctx_ = ctx;
  xSemaphoreGive(mutex_);
}

void SensorService::setEventCallbacks(WeightCallback on_weight, EnvCallback on_env, void* ctx) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  weight_cb_ = on_weight;
  env_cb_ = on_env;
  event_ctx_ = ctx;
  xSemaphoreGive(mutex_);
}

void SensorService::taskEntry(void* arg) { static_cast<SensorService*>(arg)->run(); }

void SensorService::run() {
  drivers::Hx711 hx711;
  drivers::Bme280 bme280;
  drivers::Buttons buttons;
  drivers::StatusLed led;
  domain::ScaleFilter filter(filter_config_);
  domain::Calibration calibration;

  if (hx711.init(pins_.hx711_dout, pins_.hx711_sck) != ESP_OK) ESP_LOGE(kTag, "hx711 init failed");
  if (bme280.init(pins_.i2c_sda, pins_.i2c_scl, pins_.bme280_address) != ESP_OK) {
    ESP_LOGW(kTag, "bme280 unavailable, environment data disabled");
  }
  if (buttons.init(pins_.buttons.data(), pins_.button_count) != ESP_OK) ESP_LOGE(kTag, "buttons init failed");
  if (led.init(pins_.led) != ESP_OK) ESP_LOGE(kTag, "led init failed");
  esp_task_wdt_add(nullptr);

  std::array<int32_t, kRawWindow> raw_ring{};
  std::size_t raw_head = 0;
  std::size_t raw_count = 0;
  uint32_t samples = 0;
  uint32_t errors = 0;
  int32_t raw_last = 0;
  uint32_t last_sample_ms = 0;
  bool has_env = false;
  drivers::Bme280Reading env{};
  uint32_t env_ms = 0;
  bool env_due = true;

  TickType_t wake = xTaskGetTickCount();
  for (;;) {
    vTaskDelayUntil(&wake, pdMS_TO_TICKS(kTickMs));
    esp_task_wdt_reset();
    const uint32_t now = nowMs();

    // Calibration changes come from other tasks.
    xSemaphoreTake(mutex_, portMAX_DELAY);
    const bool apply_cal = calibration_pending_;
    if (apply_cal) {
      calibration = pending_calibration_;
      calibration_pending_ = false;
    }
    ButtonCallback cb = button_cb_;
    void* cb_ctx = button_ctx_;
    WeightCallback weight_cb = weight_cb_;
    EnvCallback env_cb = env_cb_;
    void* event_ctx = event_ctx_;
    xSemaphoreGive(mutex_);
    if (apply_cal) {
      filter.reset();
      ESP_LOGI(kTag, "calibration offset=%ld upg=%.4f valid=%d", static_cast<long>(calibration.offset_raw),
               static_cast<double>(calibration.units_per_gram), calibration.valid());
    }

    // Buttons and LED
    const drivers::Buttons::Events events = buttons.poll(now);
    for (std::size_t i = 0; i < buttons.count(); ++i) {
      if (events[i] == drivers::ButtonEvent::kNone) continue;
      led.pulse(now, 300);
      ESP_LOGI(kTag, "button %u %s", static_cast<unsigned>(i),
               events[i] == drivers::ButtonEvent::kLongPress ? "long" : "short");
      if (cb != nullptr) cb(i, events[i], cb_ctx);
    }
    if (led_pulse_.exchange(false)) led.pulse(now);
    led.setPattern(calibration.valid() ? led_pattern_.load() : drivers::LedPattern::kError, now);
    led.tick(now);

    // HX711: non-blocking, only when a conversion is ready
    if (hx711.isReady()) {
      int32_t raw = 0;
      if (hx711.read(raw, 0) == ESP_OK) {
        ++samples;
        raw_last = raw;
        last_sample_ms = now;
        raw_ring[raw_head] = raw;
        raw_head = (raw_head + 1) % kRawWindow;
        raw_count = std::min(raw_count + 1, kRawWindow);
        if (calibration.valid() && filter.push(calibration.toGrams(raw), now) && weight_cb != nullptr) {
          weight_cb(filter.stableValue(), now, event_ctx);
        }
      } else {
        ++errors;
      }
    }

    // BME280 once per period (blocks this task ~10 ms, nothing else)
    if (bme280.available() && (env_due || (now - env_ms) >= kEnvPeriodMs)) {
      env_due = false;
      env_ms = now;
      has_env = bme280.measure(env) == ESP_OK;
      if (!has_env) {
        ESP_LOGW(kTag, "bme280 read failed");
      } else if (env_cb != nullptr) {
        env_cb(env.temp_c, env.humidity_pct, env.pressure_hpa, event_ctx);
      }
    }

    int64_t sum = 0;
    int32_t lo = raw_count > 0 ? raw_ring[0] : 0;
    int32_t hi = lo;
    for (std::size_t i = 0; i < raw_count; ++i) {
      sum += raw_ring[i];
      lo = std::min(lo, raw_ring[i]);
      hi = std::max(hi, raw_ring[i]);
    }

    SensorSnapshot s;
    s.hx711_ok = samples > 0 && (now - last_sample_ms) < kHx711StaleMs;
    s.samples = samples;
    s.read_errors = errors;
    s.raw_last = raw_last;
    s.raw_count = static_cast<uint8_t>(raw_count);
    s.raw_mean = raw_count > 0 ? static_cast<int32_t>(sum / static_cast<int64_t>(raw_count)) : 0;
    s.raw_spread = hi - lo;
    s.calibrated = calibration.valid();
    s.weight_valid = s.calibrated && s.hx711_ok && filter.hasValue();
    s.filtered_g = filter.hasValue() ? filter.filtered() : 0.0F;
    s.stable = s.weight_valid && filter.stable();
    s.stable_g = filter.stableValue();
    s.env_ok = has_env;
    s.temp_c = env.temp_c;
    s.humidity_pct = env.humidity_pct;
    s.pressure_hpa = env.pressure_hpa;
    s.env_age_ms = now - env_ms;
    s.stack_free_bytes = uxTaskGetStackHighWaterMark(nullptr);

    xSemaphoreTake(mutex_, portMAX_DELAY);
    snapshot_ = s;
    xSemaphoreGive(mutex_);
  }
}

}  // namespace fsense::services
