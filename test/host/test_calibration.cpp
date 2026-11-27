#include <gtest/gtest.h>

#include "domain/calibration.hpp"

using namespace fsense::domain;

TEST(Calibration, InvalidByDefault) { EXPECT_FALSE(Calibration{}.valid()); }

TEST(Calibration, ConvertsRawToGrams) {
  const Calibration c{-87268, 24.6356F};
  ASSERT_TRUE(c.valid());
  EXPECT_NEAR(c.toGrams(-87268 + 24636), 1000.0F, 0.1F);
}

TEST(Calibration, ComputesUnitsPerGram) {
  const auto upg = computeUnitsPerGram(-87268 + 12318, -87268, 500.0F);
  ASSERT_TRUE(upg.has_value());
  EXPECT_NEAR(*upg, 24.636F, 1e-3F);
}

TEST(Calibration, RejectsUnusableInputs) {
  EXPECT_FALSE(computeUnitsPerGram(100, 100, 500.0F).has_value());   // no delta
  EXPECT_FALSE(computeUnitsPerGram(200, 100, 0.0F).has_value());     // zero weight
  EXPECT_FALSE(computeUnitsPerGram(200, 100, -5.0F).has_value());
}
