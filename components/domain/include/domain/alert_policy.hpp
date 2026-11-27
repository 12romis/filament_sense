#pragma once

// Remaining-filament and humidity alerts with hysteresis (refactor plan §2.4).

#include <cstdint>
#include <optional>

namespace fsense::domain {

enum class WeightAlert : uint8_t { kNone = 0, kWarn, kCrit };

struct WeightAlertConfig {
  float warn_g = 300.0F;
  float crit_g = 100.0F;
  float hyst_g = 20.0F;
};

// Each level fires once; it re-arms when remaining rises above level + hysteresis
// (for example after a new spool) or on reset().
class WeightAlerts {
 public:
  explicit WeightAlerts(const WeightAlertConfig& config = {}) : config_(config) {}

  void configure(const WeightAlertConfig& config) { config_ = config; }
  void reset() { sent_mask_ = 0; }

  // Returns the alert to send now, if any. Only active spools raise alerts.
  WeightAlert evaluate(float remaining_g, bool spool_active);

  // Bit 0 = warn sent, bit 1 = crit sent; persisted across reboots.
  uint8_t sentMask() const { return sent_mask_; }
  void restore(uint8_t mask) { sent_mask_ = mask & 0x03U; }

 private:
  static constexpr uint8_t kWarnBit = 0x01;
  static constexpr uint8_t kCritBit = 0x02;

  WeightAlertConfig config_;
  uint8_t sent_mask_ = 0;
};

enum class HumidityLevel : uint8_t { kOk = 0, kWarn, kCrit };

struct HumidityAlertConfig {
  float warn_pct = 40.0F;
  float crit_pct = 50.0F;
  float hyst_pct = 3.0F;
  uint32_t min_duration_ms = 10 * 60 * 1000;  // level must hold this long before it changes
};

class HumidityAlerts {
 public:
  explicit HumidityAlerts(const HumidityAlertConfig& config = {}) : config_(config) {}

  void configure(const HumidityAlertConfig& config) { config_ = config; }

  // Returns the new level when it changes.
  std::optional<HumidityLevel> evaluate(float humidity_pct, uint32_t now_ms);

  HumidityLevel level() const { return level_; }

 private:
  HumidityLevel classify(float humidity_pct) const;

  HumidityAlertConfig config_;
  HumidityLevel level_ = HumidityLevel::kOk;
  HumidityLevel pending_ = HumidityLevel::kOk;
  uint32_t pending_since_ms_ = 0;
};

}  // namespace fsense::domain
