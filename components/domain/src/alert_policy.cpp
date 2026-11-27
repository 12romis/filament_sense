#include "domain/alert_policy.hpp"

#include <cmath>

namespace fsense::domain {

WeightAlert WeightAlerts::evaluate(float remaining_g, bool spool_active) {
  if (!spool_active || !std::isfinite(remaining_g)) {
    return WeightAlert::kNone;
  }

  if (remaining_g > config_.warn_g + config_.hyst_g) {
    sent_mask_ &= static_cast<uint8_t>(~kWarnBit);
  }
  if (remaining_g > config_.crit_g + config_.hyst_g) {
    sent_mask_ &= static_cast<uint8_t>(~kCritBit);
  }

  if (remaining_g <= config_.crit_g && (sent_mask_ & kCritBit) == 0) {
    sent_mask_ |= kCritBit | kWarnBit;  // no stale "warning" after a critical one
    return WeightAlert::kCrit;
  }
  if (remaining_g <= config_.warn_g && (sent_mask_ & kWarnBit) == 0) {
    sent_mask_ |= kWarnBit;
    return WeightAlert::kWarn;
  }
  return WeightAlert::kNone;
}

HumidityLevel HumidityAlerts::classify(float humidity_pct) const {
  if (humidity_pct >= config_.crit_pct) {
    return HumidityLevel::kCrit;
  }
  if (humidity_pct >= config_.warn_pct) {
    return HumidityLevel::kWarn;
  }
  return HumidityLevel::kOk;
}

std::optional<HumidityLevel> HumidityAlerts::evaluate(float humidity_pct, uint32_t now_ms) {
  if (!std::isfinite(humidity_pct)) {
    return std::nullopt;
  }

  // Going up uses the plain thresholds, going down requires dropping hysteresis below them.
  HumidityLevel candidate = level_;
  const HumidityLevel up = classify(humidity_pct);
  const HumidityLevel down = classify(humidity_pct + config_.hyst_pct);
  if (up > level_) {
    candidate = up;
  } else if (down < level_) {
    candidate = down;
  }

  if (candidate == level_) {
    pending_ = level_;
    return std::nullopt;
  }
  if (candidate != pending_) {
    pending_ = candidate;
    pending_since_ms_ = now_ms;
  }
  if ((now_ms - pending_since_ms_) < config_.min_duration_ms) {
    return std::nullopt;
  }
  level_ = candidate;
  return level_;
}

}  // namespace fsense::domain
