#include <gtest/gtest.h>

#include <cmath>

#include "domain/alert_policy.hpp"

using namespace fsense::domain;

TEST(WeightAlerts, FiresEachLevelOnce) {
  WeightAlerts a;
  EXPECT_EQ(a.evaluate(500.0F, true), WeightAlert::kNone);
  EXPECT_EQ(a.evaluate(299.0F, true), WeightAlert::kWarn);
  EXPECT_EQ(a.evaluate(250.0F, true), WeightAlert::kNone);
  EXPECT_EQ(a.evaluate(99.0F, true), WeightAlert::kCrit);
  EXPECT_EQ(a.evaluate(50.0F, true), WeightAlert::kNone);
}

TEST(WeightAlerts, NoChatterAroundThreshold) {
  WeightAlerts a;
  EXPECT_EQ(a.evaluate(299.0F, true), WeightAlert::kWarn);
  EXPECT_EQ(a.evaluate(305.0F, true), WeightAlert::kNone);  // within hysteresis: stays sent
  EXPECT_EQ(a.evaluate(299.0F, true), WeightAlert::kNone);
}

TEST(WeightAlerts, RearmsAboveHysteresis) {
  WeightAlerts a;
  a.evaluate(90.0F, true);
  EXPECT_EQ(a.sentMask(), 0x03);
  EXPECT_EQ(a.evaluate(1000.0F, true), WeightAlert::kNone);  // new spool
  EXPECT_EQ(a.sentMask(), 0x00);
  EXPECT_EQ(a.evaluate(290.0F, true), WeightAlert::kWarn);
}

TEST(WeightAlerts, JumpStraightToCriticalSkipsWarning) {
  WeightAlerts a;
  EXPECT_EQ(a.evaluate(50.0F, true), WeightAlert::kCrit);
  EXPECT_EQ(a.evaluate(60.0F, true), WeightAlert::kNone);
}

TEST(WeightAlerts, InactiveSpoolOrNanNeverAlerts) {
  WeightAlerts a;
  EXPECT_EQ(a.evaluate(10.0F, false), WeightAlert::kNone);
  EXPECT_EQ(a.evaluate(std::nanf(""), true), WeightAlert::kNone);
}

TEST(WeightAlerts, RestoreAndReset) {
  WeightAlerts a;
  a.restore(0xFF);
  EXPECT_EQ(a.sentMask(), 0x03);
  EXPECT_EQ(a.evaluate(50.0F, true), WeightAlert::kNone);
  a.reset();
  EXPECT_EQ(a.evaluate(50.0F, true), WeightAlert::kCrit);
}

TEST(HumidityAlerts, NeedsMinimumDuration) {
  HumidityAlertConfig cfg;
  cfg.min_duration_ms = 1000;
  HumidityAlerts h(cfg);
  EXPECT_FALSE(h.evaluate(45.0F, 0).has_value());
  EXPECT_FALSE(h.evaluate(45.0F, 500).has_value());
  const auto lvl = h.evaluate(45.0F, 1000);
  ASSERT_TRUE(lvl.has_value());
  EXPECT_EQ(*lvl, HumidityLevel::kWarn);
}

TEST(HumidityAlerts, ShortSpikeIsIgnored) {
  HumidityAlertConfig cfg;
  cfg.min_duration_ms = 1000;
  HumidityAlerts h(cfg);
  h.evaluate(55.0F, 0);
  h.evaluate(30.0F, 500);   // back to normal before the duration elapsed
  EXPECT_FALSE(h.evaluate(30.0F, 2000).has_value());
  EXPECT_EQ(h.level(), HumidityLevel::kOk);
}

TEST(HumidityAlerts, HysteresisOnTheWayDown) {
  HumidityAlertConfig cfg;
  cfg.min_duration_ms = 0;
  HumidityAlerts h(cfg);
  ASSERT_EQ(*h.evaluate(52.0F, 0), HumidityLevel::kCrit);
  EXPECT_FALSE(h.evaluate(48.0F, 1).has_value());  // above 50 - 3
  ASSERT_EQ(*h.evaluate(46.0F, 2), HumidityLevel::kWarn);
  EXPECT_FALSE(h.evaluate(38.0F, 3).has_value());  // above 40 - 3
  ASSERT_EQ(*h.evaluate(36.0F, 4), HumidityLevel::kOk);
  EXPECT_FALSE(h.evaluate(std::nanf(""), 5).has_value());
}
