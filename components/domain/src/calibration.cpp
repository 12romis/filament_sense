#include "domain/calibration.hpp"

#include <cmath>

namespace fsense::domain {

bool Calibration::valid() const {
  return std::isfinite(units_per_gram) && std::fabs(units_per_gram) > 1e-6F;
}

float Calibration::toGrams(int32_t raw) const {
  return static_cast<float>(static_cast<int64_t>(raw) - offset_raw) / units_per_gram;
}

std::optional<float> computeUnitsPerGram(int32_t raw_with_weight, int32_t offset_raw,
                                         float known_grams) {
  if (!std::isfinite(known_grams) || known_grams <= 0.0F) {
    return std::nullopt;
  }
  const int64_t delta = static_cast<int64_t>(raw_with_weight) - offset_raw;
  if (delta == 0) {
    return std::nullopt;
  }
  return static_cast<float>(delta) / known_grams;
}

}  // namespace fsense::domain
