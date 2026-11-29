#include "domain/power_policy.hpp"

namespace fsense::domain {
namespace {
constexpr float kEmaAlpha = 0.3F;   // ~3 readings to follow a step in load
constexpr uint8_t kLevelHysteresis = 5;
constexpr uint8_t kFullRearmSoc = 95;
}  // namespace

uint32_t PowerPolicy::runtimeMinutes() const {
  if (!has_reading_ || out_w_avg_ < 1.0F) return 0;
  const float wh = static_cast<float>(config_.capacity_wh) * static_cast<float>(last_.soc) / 100.0F;
  return static_cast<uint32_t>(wh / out_w_avg_ * 60.0F);
}

std::optional<PowerEvent> PowerPolicy::onReading(const PowerReading& r, uint32_t now_ms) {
  const bool first = !has_reading_;
  out_w_avg_ = first ? static_cast<float>(r.outW())
                     : out_w_avg_ + kEmaAlpha * (static_cast<float>(r.outW()) - out_w_avg_);
  last_ = r;
  has_reading_ = true;
  last_reading_ms_ = now_ms;

  PowerEvent ev;
  ev.soc = r.soc;
  ev.out_w = r.outW();

  if (link_lost_reported_) {
    link_lost_reported_ = false;
    ev.type = PowerEventType::kLinkRestored;
    ev.runtime_min = runtimeMinutes();
    return ev;
  }

  const bool grid = r.gridPresent();
  if (first) {
    // Booting on battery is already an outage; no "started" event for its unknown beginning.
    grid_seen_ = grid;
    grid_change_ms_ = now_ms;
    outage_ = !grid;
    outage_started_ms_ = now_ms;
    outage_start_soc_ = r.soc;
    full_sent_ = r.soc >= 100;  // already full before we started watching: nothing to announce
    return std::nullopt;
  }
  if (grid != grid_seen_) {
    grid_seen_ = grid;
    grid_change_ms_ = now_ms;
    if (!grid) grid_lost_soc_ = r.soc;  // charge when the grid went, not when we announce it
  }

  if (!outage_ && !grid && now_ms - grid_change_ms_ >= config_.outage_delay_ms) {
    outage_ = true;
    outage_started_ms_ = grid_change_ms_;
    outage_start_soc_ = grid_lost_soc_;
    warn_sent_ = r.soc <= config_.soc_warn;  // starting already low: report the crit level only
    crit_sent_ = false;
    ev.type = PowerEventType::kOutageStarted;
    ev.runtime_min = runtimeMinutes();
    return ev;
  }
  if (outage_ && grid && now_ms - grid_change_ms_ >= config_.restore_delay_ms) {
    outage_ = false;
    warn_sent_ = false;
    crit_sent_ = false;
    ev.type = PowerEventType::kOutageEnded;
    ev.duration_s = (grid_change_ms_ - outage_started_ms_) / 1000U;
    ev.soc_used = outage_start_soc_ > r.soc ? static_cast<uint8_t>(outage_start_soc_ - r.soc) : 0;
    return ev;
  }

  if (outage_) {
    if (!crit_sent_ && r.soc <= config_.soc_crit) {
      crit_sent_ = true;
      warn_sent_ = true;
      ev.type = PowerEventType::kSocCrit;
      ev.runtime_min = runtimeMinutes();
      return ev;
    }
    if (!warn_sent_ && r.soc <= config_.soc_warn) {
      warn_sent_ = true;
      ev.type = PowerEventType::kSocWarn;
      ev.runtime_min = runtimeMinutes();
      return ev;
    }
    // A charger plugged in mid-outage (solar): allow the levels to fire again later.
    if (warn_sent_ && r.soc > config_.soc_warn + kLevelHysteresis) warn_sent_ = false;
    if (crit_sent_ && r.soc > config_.soc_crit + kLevelHysteresis) crit_sent_ = false;
  }

  if (!full_sent_ && r.soc >= 100 && grid) {
    full_sent_ = true;
    ev.type = PowerEventType::kFullyCharged;
    return ev;
  }
  if (full_sent_ && r.soc < kFullRearmSoc) full_sent_ = false;
  return std::nullopt;
}

std::optional<PowerEvent> PowerPolicy::onTick(uint32_t now_ms) {
  if (!has_reading_ || link_lost_reported_ || now_ms - last_reading_ms_ < config_.link_lost_ms) {
    return std::nullopt;
  }
  link_lost_reported_ = true;
  PowerEvent ev;
  ev.type = PowerEventType::kLinkLost;
  ev.soc = last_.soc;
  ev.duration_s = (now_ms - last_reading_ms_) / 1000U;
  return ev;
}

}  // namespace fsense::domain
