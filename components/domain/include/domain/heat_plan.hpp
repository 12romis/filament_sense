#pragma once

// Stepped bed heating so the glass plate is not thermally shocked
// (ported from the Arduino Application::buildHeatSteps).

#include <array>
#include <cstddef>
#include <optional>

namespace fsense::domain {

struct HeatPlanConfig {
  int start_c = 25;
  int step_c = 9;
};

struct HeatPlan {
  static constexpr std::size_t kMaxSteps = 8;
  std::array<int, kMaxSteps> steps{};
  std::size_t count = 0;
};

// Steps start at the current bed temperature when known; the last step is always target.
// target_c <= 0 yields an empty plan.
HeatPlan buildHeatPlan(int target_c, std::optional<float> current_bed_c,
                       const HeatPlanConfig& config = {});

}  // namespace fsense::domain
