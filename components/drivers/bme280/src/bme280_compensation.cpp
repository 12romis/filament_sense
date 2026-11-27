#include "bme280/bme280_compensation.hpp"

namespace fsense::drivers::bme280 {
namespace {

uint16_t u16le(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
int16_t s16le(const uint8_t* p) { return static_cast<int16_t>(u16le(p)); }

}  // namespace

Calibration parseCalibration(const uint8_t tp[26], const uint8_t h[7]) {
  Calibration c;
  c.t1 = u16le(&tp[0]);
  c.t2 = s16le(&tp[2]);
  c.t3 = s16le(&tp[4]);
  c.p1 = u16le(&tp[6]);
  c.p2 = s16le(&tp[8]);
  c.p3 = s16le(&tp[10]);
  c.p4 = s16le(&tp[12]);
  c.p5 = s16le(&tp[14]);
  c.p6 = s16le(&tp[16]);
  c.p7 = s16le(&tp[18]);
  c.p8 = s16le(&tp[20]);
  c.p9 = s16le(&tp[22]);
  c.h1 = tp[25];  // 0xA1
  c.h2 = s16le(&h[0]);
  c.h3 = h[2];
  c.h4 = static_cast<int16_t>((static_cast<int8_t>(h[3]) * 16) | (h[4] & 0x0F));
  c.h5 = static_cast<int16_t>((static_cast<int8_t>(h[5]) * 16) | (h[4] >> 4));
  c.h6 = static_cast<int8_t>(h[6]);
  return c;
}

RawSample parseRaw(const uint8_t d[8]) {
  RawSample r;
  r.adc_p = (static_cast<int32_t>(d[0]) << 12) | (static_cast<int32_t>(d[1]) << 4) | (d[2] >> 4);
  r.adc_t = (static_cast<int32_t>(d[3]) << 12) | (static_cast<int32_t>(d[4]) << 4) | (d[5] >> 4);
  r.adc_h = (static_cast<int32_t>(d[6]) << 8) | d[7];
  return r;
}

Compensated compensate(const Calibration& c, const RawSample& raw) {
  Compensated out;

  // Temperature
  const int32_t adc_t = raw.adc_t;
  int32_t var1 = ((((adc_t >> 3) - (static_cast<int32_t>(c.t1) << 1))) * c.t2) >> 11;
  int32_t var2 = (((((adc_t >> 4) - static_cast<int32_t>(c.t1)) *
                    ((adc_t >> 4) - static_cast<int32_t>(c.t1))) >> 12) * c.t3) >> 14;
  const int32_t t_fine = var1 + var2;
  out.temp_c_x100 = (t_fine * 5 + 128) >> 8;

  // Pressure
  int64_t p1 = static_cast<int64_t>(t_fine) - 128000;
  int64_t p2 = p1 * p1 * c.p6;
  p2 = p2 + ((p1 * c.p5) << 17);
  p2 = p2 + (static_cast<int64_t>(c.p4) << 35);
  p1 = ((p1 * p1 * c.p3) >> 8) + ((p1 * c.p2) << 12);
  p1 = (((static_cast<int64_t>(1) << 47) + p1) * c.p1) >> 33;
  if (p1 != 0) {
    int64_t p = 1048576 - raw.adc_p;
    p = (((p << 31) - p2) * 3125) / p1;
    p1 = (static_cast<int64_t>(c.p9) * (p >> 13) * (p >> 13)) >> 25;
    p2 = (static_cast<int64_t>(c.p8) * p) >> 19;
    p = ((p + p1 + p2) >> 8) + (static_cast<int64_t>(c.p7) << 4);
    out.pressure_q24_8 = static_cast<uint32_t>(p);
  }

  // Humidity
  int32_t v = t_fine - 76800;
  v = (((((raw.adc_h << 14) - (static_cast<int32_t>(c.h4) << 20) - (static_cast<int32_t>(c.h5) * v)) +
         16384) >> 15) *
       (((((((v * c.h6) >> 10) * (((v * static_cast<int32_t>(c.h3)) >> 11) + 32768)) >> 10) +
          2097152) * c.h2 + 8192) >> 14));
  v = v - (((((v >> 15) * (v >> 15)) >> 7) * static_cast<int32_t>(c.h1)) >> 4);
  v = v < 0 ? 0 : v;
  v = v > 419430400 ? 419430400 : v;
  out.humidity_q22_10 = static_cast<uint32_t>(v >> 12);
  return out;
}

}  // namespace fsense::drivers::bme280
