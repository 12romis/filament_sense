#include <gtest/gtest.h>

#include "domain/heat_plan.hpp"

using namespace fsense::domain;

TEST(HeatPlan, ColdBedStepsFromStart) {
  const HeatPlan p = buildHeatPlan(61, std::nullopt);
  const int expected[] = {25, 34, 43, 52, 61};
  ASSERT_EQ(p.count, 5U);
  for (std::size_t i = 0; i < p.count; ++i) EXPECT_EQ(p.steps[i], expected[i]);
}

TEST(HeatPlan, SkipsStepsBelowCurrentTemperature) {
  const HeatPlan p = buildHeatPlan(61, 40.0F);
  ASSERT_EQ(p.count, 3U);  // 43, 52, 61
  EXPECT_EQ(p.steps[0], 43);
  EXPECT_EQ(p.steps[2], 61);
}

TEST(HeatPlan, AlreadyHotIsSingleStep) {
  const HeatPlan p = buildHeatPlan(55, 60.0F);
  ASSERT_EQ(p.count, 1U);
  EXPECT_EQ(p.steps[0], 55);
}

TEST(HeatPlan, CapsNumberOfSteps) {
  const HeatPlan p = buildHeatPlan(110, std::nullopt);
  EXPECT_EQ(p.count, HeatPlan::kMaxSteps);
  EXPECT_EQ(p.steps[p.count - 1], 110);
}

TEST(HeatPlan, ZeroTargetIsEmpty) {
  EXPECT_EQ(buildHeatPlan(0, std::nullopt).count, 0U);
}
