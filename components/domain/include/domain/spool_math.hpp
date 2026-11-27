#pragma once

// Spool accounting formulas (ADR 0005). Core (empty spool) weight is optional.

#include <optional>

namespace fsense::domain {

struct SpoolParams {
  float nominal_net_g = 0.0F;          // filament net weight from the label
  std::optional<float> core_g;         // empty spool weight, only if actually known
  float baseline_gross_g = 0.0F;       // fresh stable gross weight at registration
};

struct PlausibilityLimits {
  float core_min_g = 80.0F;
  float core_max_g = 450.0F;
};

// Filament used since registration; exact up to scale noise.
float consumedGrams(float baseline_gross_g, float current_gross_g);

// Filament on the spool at registration: absolute when core is known, label otherwise.
float netStartGrams(const SpoolParams& spool);

float remainingGrams(const SpoolParams& spool, float current_gross_g);

// What the core would weigh if the label were exact; used only as a sanity check.
float impliedCoreGrams(float baseline_gross_g, float nominal_net_g);

bool isPlausibleCore(float implied_core_g, const PlausibilityLimits& limits);

// +/- uncertainty of remaining caused by label inaccuracy; 0 when core is known.
float remainingToleranceGrams(const SpoolParams& spool, float net_tolerance_pct);

}  // namespace fsense::domain
