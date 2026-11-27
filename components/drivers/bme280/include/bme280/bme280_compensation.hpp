#pragma once

// BME280 calibration parsing and integer compensation from the Bosch datasheet (rev 1.6, §4.2.3).
// Pure C++, host-tested.

#include <cstdint>

namespace fsense::drivers::bme280 {

struct Calibration {
  uint16_t t1 = 0;
  int16_t t2 = 0, t3 = 0;
  uint16_t p1 = 0;
  int16_t p2 = 0, p3 = 0, p4 = 0, p5 = 0, p6 = 0, p7 = 0, p8 = 0, p9 = 0;
  uint8_t h1 = 0;
  int16_t h2 = 0;
  uint8_t h3 = 0;
  int16_t h4 = 0, h5 = 0;
  int8_t h6 = 0;
};

// tp: registers 0x88..0xA1 (26 bytes), h: registers 0xE1..0xE7 (7 bytes).
Calibration parseCalibration(const uint8_t tp[26], const uint8_t h[7]);

struct RawSample {
  int32_t adc_t = 0;
  int32_t adc_p = 0;
  int32_t adc_h = 0;
};

// data: registers 0xF7..0xFE (8 bytes).
RawSample parseRaw(const uint8_t data[8]);

inline constexpr int32_t kSkippedTP = 0x80000;  // value of a disabled/skipped T or P channel
inline constexpr int32_t kSkippedH = 0x8000;

struct Compensated {
  int32_t temp_c_x100 = 0;      // 0.01 degC
  uint32_t pressure_q24_8 = 0;  // Pa in Q24.8
  uint32_t humidity_q22_10 = 0; // %RH in Q22.10
};

Compensated compensate(const Calibration& cal, const RawSample& raw);

}  // namespace fsense::drivers::bme280
