#include <gtest/gtest.h>

#include "domain/spool_math.hpp"

using namespace fsense::domain;

TEST(SpoolMath, ConsumedIsBaselineMinusCurrent) {
  EXPECT_FLOAT_EQ(consumedGrams(1243.0F, 1000.0F), 243.0F);
}

TEST(SpoolMath, RemainingUsesLabelWhenCoreUnknown) {
  const SpoolParams spool{1000.0F, std::nullopt, 1243.0F};
  EXPECT_FLOAT_EQ(netStartGrams(spool), 1000.0F);
  EXPECT_FLOAT_EQ(remainingGrams(spool, 1043.0F), 800.0F);
}

TEST(SpoolMath, RemainingIsAbsoluteWhenCoreKnown) {
  const SpoolParams spool{1000.0F, 250.0F, 1265.0F};  // real net 1015 g
  EXPECT_FLOAT_EQ(netStartGrams(spool), 1015.0F);
  EXPECT_FLOAT_EQ(remainingGrams(spool, 1065.0F), 815.0F);
}

TEST(SpoolMath, ImpliedCoreInRangeIsPlausible) {
  EXPECT_TRUE(isPlausibleCore(impliedCoreGrams(1243.0F, 1000.0F), PlausibilityLimits{}));
}

TEST(SpoolMath, WrongNominalIsDetected) {
  // 750 g spool with ~250 g core entered as 1000 g -> implied core ~0 g.
  EXPECT_FALSE(isPlausibleCore(impliedCoreGrams(1000.0F, 1000.0F), PlausibilityLimits{}));
}

TEST(SpoolMath, SpoolNotFullyOnPlatformIsDetected) {
  // Gross smaller than nominal -> negative implied core.
  EXPECT_FALSE(isPlausibleCore(impliedCoreGrams(600.0F, 1000.0F), PlausibilityLimits{}));
}

TEST(SpoolMath, ToleranceOnlyWithoutKnownCore) {
  EXPECT_FLOAT_EQ(remainingToleranceGrams({1000.0F, std::nullopt, 1243.0F}, 3.0F), 30.0F);
  EXPECT_FLOAT_EQ(remainingToleranceGrams({1000.0F, 250.0F, 1243.0F}, 3.0F), 0.0F);
}
