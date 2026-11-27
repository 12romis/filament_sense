#pragma once

// Scale calibration: zero offset of the empty platform + raw units per gram.
// Never mixed with spool accounting (ADR 0005).

#include <cstdint>
#include <optional>

namespace fsense::domain {

struct Calibration {
  int32_t offset_raw = 0;
  float units_per_gram = 0.0F;

  bool valid() const;
  float toGrams(int32_t raw) const;  // requires valid()
};

// Coefficient from a reading with a known weight; nullopt when inputs are unusable.
std::optional<float> computeUnitsPerGram(int32_t raw_with_weight, int32_t offset_raw,
                                         float known_grams);

}  // namespace fsense::domain
