#include <gtest/gtest.h>

#include "bme280/bme280_compensation.hpp"

using namespace fsense::drivers::bme280;

namespace {

// Worked example from the Bosch BMP280 datasheet (§3.12): same T/P algorithm as the BME280.
Calibration datasheetCalibration() {
  Calibration c;
  c.t1 = 27504; c.t2 = 26435; c.t3 = -1000;
  c.p1 = 36477; c.p2 = -10685; c.p3 = 3024; c.p4 = 2855; c.p5 = 140;
  c.p6 = -7; c.p7 = 15500; c.p8 = -14600; c.p9 = 6000;
  return c;
}

}  // namespace

TEST(Bme280Compensation, DatasheetTemperatureAndPressure) {
  RawSample raw;
  raw.adc_t = 519888;
  raw.adc_p = 415148;
  raw.adc_h = 0;
  const Compensated out = compensate(datasheetCalibration(), raw);
  EXPECT_EQ(out.temp_c_x100, 2508);                                  // 25.08 degC
  EXPECT_NEAR(out.pressure_q24_8 / 256.0, 100653.27, 1.0);           // Pa
}

TEST(Bme280Compensation, HumidityIsClampedToRange) {
  Calibration c = datasheetCalibration();
  c.h1 = 75; c.h2 = 362; c.h3 = 0; c.h4 = 313; c.h5 = 50; c.h6 = 30;
  RawSample raw{519888, 415148, 0};
  EXPECT_EQ(compensate(c, raw).humidity_q22_10, 0U);
  raw.adc_h = 0xFFFF;
  EXPECT_LE(compensate(c, raw).humidity_q22_10, 100U * 1024U);
}

TEST(Bme280Compensation, ParsesCalibrationRegisters) {
  uint8_t tp[26] = {};
  tp[0] = 0x70; tp[1] = 0x6B;   // t1 = 27504
  tp[2] = 0x43; tp[3] = 0x67;   // t2 = 26435
  tp[4] = 0x18; tp[5] = 0xFC;   // t3 = -1000
  tp[25] = 75;                  // h1 (0xA1)
  const uint8_t h[7] = {0x6A, 0x01, 0x00, 0x13, 0x29, 0x03, 0x1E};
  const Calibration c = parseCalibration(tp, h);
  EXPECT_EQ(c.t1, 27504);
  EXPECT_EQ(c.t2, 26435);
  EXPECT_EQ(c.t3, -1000);
  EXPECT_EQ(c.h1, 75);
  EXPECT_EQ(c.h2, 362);
  EXPECT_EQ(c.h4, (0x13 * 16) | 0x09);  // E4 << 4 | E5[3:0]
  EXPECT_EQ(c.h5, (0x03 * 16) | 0x02);  // E6 << 4 | E5[7:4]
  EXPECT_EQ(c.h6, 30);
}

TEST(Bme280Compensation, NegativeH4IsSignExtended) {
  const uint8_t tp[26] = {};
  const uint8_t h[7] = {0, 0, 0, 0xFF, 0x0F, 0, 0};
  EXPECT_EQ(parseCalibration(tp, h).h4, -1);
}

TEST(Bme280Compensation, ParsesRawFrame) {
  const uint8_t d[8] = {0x65, 0x5A, 0xC0, 0x7E, 0xED, 0x00, 0x6E, 0x8F};
  const RawSample r = parseRaw(d);
  EXPECT_EQ(r.adc_p, (0x65 << 12) | (0x5A << 4) | 0xC);
  EXPECT_EQ(r.adc_t, (0x7E << 12) | (0xED << 4) | 0x0);
  EXPECT_EQ(r.adc_h, 0x6E8F);
}
