#pragma once

// BME280 over the IDF i2c_master driver, forced mode (one conversion per request,
// no self-heating between readings).

#include <cstdint>

#include "bme280/bme280_compensation.hpp"
#include "driver/gpio.h"
#include "esp_err.h"

namespace fsense::drivers {

struct Bme280Reading {
  float temp_c = 0.0F;
  float humidity_pct = 0.0F;
  float pressure_hpa = 0.0F;
};

class Bme280 {
 public:
  // address: 0x76 (SDO -> GND) or 0x77 (SDO -> VCC).
  esp_err_t init(gpio_num_t sda, gpio_num_t scl, uint8_t address);
  esp_err_t measure(Bme280Reading& out);
  bool available() const { return dev_ != nullptr; }

 private:
  esp_err_t readRegs(uint8_t reg, uint8_t* buf, size_t len);
  esp_err_t writeReg(uint8_t reg, uint8_t value);

  void* bus_ = nullptr;  // i2c_master_bus_handle_t, kept opaque to avoid leaking the driver header
  void* dev_ = nullptr;  // i2c_master_dev_handle_t
  bme280::Calibration cal_{};
};

}  // namespace fsense::drivers
