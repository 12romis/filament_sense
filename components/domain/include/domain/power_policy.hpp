#pragma once

// Power station (BLUETTI) state -> outage / charge level / link events (docs/bluetti-plan.md §3).
// Pure logic: the caller feeds readings and the clock, and turns events into Telegram / EVT.

#include <cstdint>
#include <optional>

namespace fsense::domain {

struct PowerReading {
  uint8_t soc = 0;              // %
  uint16_t ac_in_w = 0;         // grid charger
  uint16_t dc_in_w = 0;         // solar / car
  uint16_t ac_out_w = 0;
  uint16_t dc_out_w = 0;
  uint16_t grid_v_x10 = 0;      // grid voltage, 0.1 V; noise of a few volts without grid
  uint16_t time_left_x10h = 0;  // station's own estimate, 0.1 h (to empty or to full), smoothed
  bool ac_on = false;
  bool dc_on = false;

  bool gridPresent() const { return grid_v_x10 >= 1000 || ac_in_w > 0; }  // >= 100 V
  bool charging() const { return ac_in_w + dc_in_w > ac_out_w + dc_out_w; }
  uint16_t outW() const { return static_cast<uint16_t>(ac_out_w + dc_out_w); }
};

struct PowerPolicyConfig {
  uint16_t capacity_wh = 512;       // AC50P
  uint32_t outage_delay_ms = 60000;  // grid must be gone this long before "outage"
  uint32_t restore_delay_ms = 30000;
  uint8_t soc_warn = 30;
  uint8_t soc_crit = 15;
  uint32_t link_lost_ms = 600000;   // no reading for 10 min
};

enum class PowerEventType : uint8_t {
  kOutageStarted,
  kOutageEnded,
  kSocWarn,
  kSocCrit,
  kFullyCharged,
  kLinkLost,
  kLinkRestored,
};

struct PowerEvent {
  PowerEventType type = PowerEventType::kOutageStarted;
  uint8_t soc = 0;
  uint16_t out_w = 0;
  uint32_t runtime_min = 0;   // estimated minutes on battery at the current load; 0 = unknown
  uint32_t duration_s = 0;    // kOutageEnded: outage length; kLinkLost: time without data
  uint8_t soc_used = 0;       // kOutageEnded: percent spent during the outage
};

class PowerPolicy {
 public:
  explicit PowerPolicy(const PowerPolicyConfig& config = {}) : config_(config) {}
  void configure(const PowerPolicyConfig& config) { config_ = config; }

  // At most one event per reading; levels are reported once per outage.
  std::optional<PowerEvent> onReading(const PowerReading& r, uint32_t now_ms);
  // Call periodically; reports a lost link once.
  std::optional<PowerEvent> onTick(uint32_t now_ms);

  bool hasReading() const { return has_reading_; }
  uint32_t lastReadingMs() const { return last_reading_ms_; }
  const PowerReading& last() const { return last_; }
  bool onBattery() const { return outage_; }
  // Minutes left at the smoothed load; when the station reports (almost) no load, from how
  // fast the charge falls. 0 = unknown.
  uint32_t runtimeMinutes() const;

 private:
  void trackDrain(const PowerReading& r, uint32_t now_ms);

  PowerPolicyConfig config_;
  PowerReading last_{};
  bool has_reading_ = false;
  uint32_t last_reading_ms_ = 0;
  bool link_lost_reported_ = false;

  float out_w_avg_ = 0.0F;  // EMA of the output power
  bool outage_ = false;
  uint32_t grid_change_ms_ = 0;  // when the grid flag last flipped
  bool grid_seen_ = true;
  uint32_t outage_started_ms_ = 0;
  uint8_t outage_start_soc_ = 0;
  uint8_t grid_lost_soc_ = 0;
  bool warn_sent_ = false;
  bool crit_sent_ = false;
  bool full_sent_ = false;

  // Idle discharge, measured between the moments the whole-percent SOC steps down.
  bool drain_tracking_ = false;
  bool drain_anchored_ = false;
  uint8_t drain_soc_ = 0;         // last SOC seen while tracking
  uint8_t drain_anchor_soc_ = 0;
  uint32_t drain_anchor_ms_ = 0;
  uint32_t drain_step_ms_ = 0;    // latest step
};

}  // namespace fsense::domain
