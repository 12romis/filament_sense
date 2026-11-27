#include "domain/spool_math.hpp"

namespace fsense::domain {

float consumedGrams(float baseline_gross_g, float current_gross_g) {
  return baseline_gross_g - current_gross_g;
}

float netStartGrams(const SpoolParams& spool) {
  if (spool.core_g.has_value()) {
    return spool.baseline_gross_g - *spool.core_g;
  }
  return spool.nominal_net_g;
}

float remainingGrams(const SpoolParams& spool, float current_gross_g) {
  return netStartGrams(spool) - consumedGrams(spool.baseline_gross_g, current_gross_g);
}

float impliedCoreGrams(float baseline_gross_g, float nominal_net_g) {
  return baseline_gross_g - nominal_net_g;
}

bool isPlausibleCore(float implied_core_g, const PlausibilityLimits& limits) {
  return implied_core_g >= limits.core_min_g && implied_core_g <= limits.core_max_g;
}

float remainingToleranceGrams(const SpoolParams& spool, float net_tolerance_pct) {
  if (spool.core_g.has_value()) {
    return 0.0F;
  }
  return spool.nominal_net_g * net_tolerance_pct / 100.0F;
}

}  // namespace fsense::domain
