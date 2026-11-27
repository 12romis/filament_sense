#include "domain/heat_plan.hpp"

#include <cmath>

namespace fsense::domain {

HeatPlan buildHeatPlan(int target_c, std::optional<float> current_bed_c,
                       const HeatPlanConfig& config) {
  HeatPlan plan;
  if (target_c <= 0 || config.step_c <= 0) {
    return plan;
  }

  int effective_start = config.start_c;
  if (current_bed_c.has_value() && std::isfinite(*current_bed_c)) {
    effective_start = static_cast<int>(*current_bed_c);
  }

  for (int t = config.start_c; t < target_c && plan.count < HeatPlan::kMaxSteps - 1;
       t += config.step_c) {
    if (t >= effective_start) {
      plan.steps[plan.count++] = t;
    }
  }
  plan.steps[plan.count++] = target_c;
  return plan;
}

}  // namespace fsense::domain
