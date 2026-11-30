#pragma once

// Active spool accounting and presence state machine (refactor plan §2.3, ADR 0005).
//
//   NONE --register--> ACTIVE --empty platform--> REMOVED --same weight--> ACTIVE
//                        |  \--runout--> FINISHED          \--other weight--> SUSPECT_NEW
//                        \--weight jump--> SUSPECT_NEW --same weight--> ACTIVE

#include <cstdint>
#include <optional>

#include "domain/fixed_string.hpp"
#include "domain/spool_math.hpp"

namespace fsense::domain {

enum class SpoolState : uint8_t { kNone = 0, kActive, kRemoved, kSuspectNew, kFinished };

enum class LedgerEvent : uint8_t { kNone = 0, kRemoved, kReturned, kSuspectNew, kFinished };

struct SpoolInfo {
  uint32_t id = 0;
  FixedStr<32> name{};
  float nominal_net_g = 0.0F;
  std::optional<float> core_g;
};

struct ActiveSpool {
  SpoolInfo info;
  float baseline_gross_g = 0.0F;
  uint32_t baseline_ts = 0;
};

struct LedgerConfig {
  float empty_platform_g = 30.0F;  // stable gross at or below this = nothing on the platform
  float same_spool_tol_g = 30.0F;  // returned within this of the last weight = same spool
  float jump_g = 150.0F;           // sudden change bigger than this = probably another spool
  PlausibilityLimits limits{};
  float net_tolerance_pct = 3.0F;
};

struct Registration {
  float gross_g = 0.0F;
  float implied_core_g = 0.0F;
  float net_start_g = 0.0F;
  bool plausible = false;
};

class SpoolLedger {
 public:
  explicit SpoolLedger(const LedgerConfig& config = {});

  void configure(const LedgerConfig& config) { config_ = config; }

  // New spool on the platform; stable_gross_g must be a fresh stable reading.
  Registration registerNew(const SpoolInfo& info, float stable_gross_g, uint32_t now_ts);

  // Previously registered spool (restored from flash or switched in the app). Without a
  // current weight the first stable reading is taken as-is: after a reboot the spool is
  // lighter than its baseline and that must not look like a swap.
  void activate(const ActiveSpool& spool, std::optional<float> current_stable_gross_g);

  // core_g <= 0 clears a known core weight. Returns false on id mismatch / no spool.
  bool update(uint32_t id, const char* name, std::optional<float> nominal_net_g,
              std::optional<float> core_g);

  bool archive(uint32_t id);

  LedgerEvent onStableWeight(float gross_g, bool during_print);
  LedgerEvent onRunout();

  SpoolState state() const { return state_; }
  bool hasSpool() const { return state_ != SpoolState::kNone; }
  const ActiveSpool& spool() const { return spool_; }  // meaningful only when hasSpool()
  // False after a reboot until the first stable reading: remainingGrams() is still the start value.
  bool weightKnown() const { return hasSpool() && !awaiting_first_weight_; }
  float lastPresentGross() const { return last_present_gross_g_; }

  std::optional<float> consumedGrams() const;
  std::optional<float> remainingGrams() const;
  float remainingToleranceGrams() const;
  bool plausible() const;

 private:
  SpoolParams params() const;
  bool isEmpty(float gross_g) const { return gross_g <= config_.empty_platform_g; }
  bool isSameAsLast(float gross_g) const;

  LedgerConfig config_;
  SpoolState state_ = SpoolState::kNone;
  ActiveSpool spool_{};
  float last_present_gross_g_ = 0.0F;
  bool awaiting_first_weight_ = false;
};

}  // namespace fsense::domain
