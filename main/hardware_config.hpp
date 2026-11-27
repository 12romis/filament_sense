#pragma once

// Board wiring — the only constants that stay in code (ADR 0008).
// Same pins as the Arduino build (include/config/HardwareConfig.h).

#include "driver/gpio.h"

namespace fsense::hw {

inline constexpr gpio_num_t kHx711Dout = GPIO_NUM_4;
inline constexpr gpio_num_t kHx711Sck = GPIO_NUM_3;

// BME280: SDO -> GND gives 0x76, SDO -> VCC gives 0x77.
inline constexpr gpio_num_t kI2cSda = GPIO_NUM_6;
inline constexpr gpio_num_t kI2cScl = GPIO_NUM_7;
inline constexpr uint8_t kBme280Address = 0x76;

// Button 1 (GPIO18): long press = BLE pairing window (F4); short press unused (was "save
// baseline" on Arduino - a new spool now needs its nominal weight, so it is set from the app).
// Button 2 (GPIO19): short press = manual Telegram report, as before.
inline constexpr gpio_num_t kButton1 = GPIO_NUM_18;
inline constexpr gpio_num_t kButton2 = GPIO_NUM_19;

inline constexpr gpio_num_t kStatusLed = GPIO_NUM_15;

}  // namespace fsense::hw
