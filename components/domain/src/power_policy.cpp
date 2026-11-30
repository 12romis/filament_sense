#include "domain/power_policy.hpp"

namespace fsense::domain {
namespace {
constexpr float kEmaAlpha = 0.3F;   // ~3 readings to follow a step in load
constexpr uint8_t kLevelHysteresis = 5;
constexpr uint8_t kFullRearmSoc = 95;
constexpr float kMinLoadW = 5.0F;   // below this the inverter's own draw dominates
constexpr uint8_t kMinDrainSteps = 2;
}  // namespace

uint32_t PowerPolicy::runtimeMinutes() const {
  if (!has_reading_) return 0;
  if (out_w_avg_ < kMinLoadW) {
    if (!drain_anchored_) return 0;
    const uint32_t steps = drain_anchor_soc_ - drain_soc_;
    if (steps < kMinDrainSteps) return 0;
    const uint64_t span_ms = drain_step_ms_ - drain_anchor_ms_;
    return static_cast<uint32_t>(span_ms * drain_soc_ / steps / 60000U);
  }
  const float wh = static_cast<float>(config_.capacity_wh) * static_cast<float>(last_.soc) / 100.0F;
  return static_cast<uint32_t>(wh / out_w_avg_ * 60.0F);
}

// The AC50P reports 0 W for small loads although it keeps discharging (-28 % in 6 h seen).
void PowerPolicy::trackDrain(const PowerReading& r, uint32_t now_ms) {
  const bool idle = !r.gridPresent() && r.dc_in_w == 0 && static_cast<float>(r.outW()) < kMinLoadW;
  if (!idle || !drain_tracking_ || r.soc > drain_soc_) {
    drain_tracking_ = idle;
    drain_anchored_ = false;
    drain_soc_ = r.soc;
    return;
  }
  if (r.soc == drain_soc_) return;
  drain_soc_ = r.soc;
  drain_step_ms_ = now_ms;
  if (!drain_anchored_) {
    drain_anchored_ = true;
    drain_anchor_soc_ = r.soc;
    drain_anchor_ms_ = now_ms;
  }
}

std::optional<PowerEvent> PowerPolicy::onReading(const PowerReading& r, uint32_t now_ms) {
  const bool first = !has_reading_;
  out_w_avg_ = first ? static_cast<float>(r.outW())
                     : out_w_avg_ + kEmaAlpha * (static_cast<float>(r.outW()) - out_w_avg_);
  trackDrain(r, now_ms);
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
