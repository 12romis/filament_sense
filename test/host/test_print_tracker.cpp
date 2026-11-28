#include <gtest/gtest.h>

#include <string>

#include "domain/print_tracker.hpp"

using namespace fsense::domain;

TEST(PrintTracker, MeasuresUsageAfterSettling) {
  PrintTracker t(30000);
  t.onPrintStarted("benchy_plate_1.gcode", 1243.0F, 0);
  EXPECT_TRUE(t.tracking());
  EXPECT_FALSE(t.onStableWeight(1200.0F, true, 60000).has_value());  // during print
  t.onPrintEnded(3600000);
  EXPECT_FALSE(t.onStableWeight(1228.0F, false, 3610000).has_value());  // still settling
  const auto u = t.onStableWeight(1228.0F, false, 3630000);
  ASSERT_TRUE(u.has_value());
  EXPECT_FLOAT_EQ(u->grams, 15.0F);
  EXPECT_EQ(u->duration_s, 3600U);
  EXPECT_STREQ(u->file.data(), "benchy_plate_1.gcode");
  EXPECT_FALSE(t.tracking());
}

TEST(PrintTracker, NoIdleWeightMeansNoTracking) {
  PrintTracker t;
  t.onPrintStarted("x.gcode", std::nullopt, 0);
  EXPECT_FALSE(t.tracking());
}

TEST(PrintTracker, HeavierAfterPrintIsDiscarded) {
  PrintTracker t(0);
  t.onPrintStarted("x.gcode", 800.0F, 0);
  t.onPrintEnded(1000);
  EXPECT_FALSE(t.onStableWeight(1250.0F, false, 2000).has_value());
  EXPECT_FALSE(t.tracking());
}

TEST(PrintTracker, CancelAndEndWithoutStart) {
  PrintTracker t(0);
  t.onPrintEnded(10);
  EXPECT_FALSE(t.tracking());
  t.onPrintStarted("x.gcode", 800.0F, 0);
  t.cancel();
  EXPECT_FALSE(t.tracking());
}

TEST(PrintTracker, LongFileNameKeepsTail) {
  PrintTracker t(0);
  const std::string name = std::string(120, 'a') + "_plate_2.gcode";
  t.onPrintStarted(name.c_str(), 800.0F, 0);
  t.onPrintEnded(1000);
  const auto u = t.onStableWeight(790.0F, false, 2000);
  ASSERT_TRUE(u.has_value());
  const std::string kept = u->file.data();
  EXPECT_EQ(kept.size(), 95U);
  EXPECT_EQ(kept.substr(kept.size() - 14), "_plate_2.gcode");
}

TEST(PrintTracker, ResumeAfterRebootReportsUsageAndDuration) {
  PrintTracker t(30000);
  // Rebooted 600 s into a print that started at 3325 g; the tick restarted near zero.
  t.resume("plate.3mf", 3325.0F, 600, 1000);
  EXPECT_TRUE(t.printing());
  t.onPrintEnded(61000);  // finished 60 s after the reboot
  const auto usage = t.onStableWeight(3300.0F, false, 61000 + 30000);
  ASSERT_TRUE(usage.has_value());
  EXPECT_NEAR(usage->grams, 25.0F, 0.01F);
  EXPECT_EQ(usage->duration_s, 660U);
  EXPECT_STREQ(usage->file.data(), "plate.3mf");
}
