#include "domain/spool_ledger.hpp"

#include <cmath>

namespace fsense::domain {

SpoolLedger::SpoolLedger(const LedgerConfig& config) : config_(config) {}

SpoolParams SpoolLedger::params() const {
  return SpoolParams{spool_.info.nominal_net_g, spool_.info.core_g, spool_.baseline_gross_g};
}

bool SpoolLedger::isSameAsLast(float gross_g) const {
  return std::fabs(gross_g - last_present_gross_g_) <= config_.same_spool_tol_g;
}

Registration SpoolLedger::registerNew(const SpoolInfo& info, float stable_gross_g,
                                      uint32_t now_ts) {
  spool_.info = info;
  spool_.baseline_gross_g = stable_gross_g;
  spool_.baseline_ts = now_ts;
  last_present_gross_g_ = stable_gross_g;
  state_ = SpoolState::kActive;
  awaiting_first_weight_ = false;

  Registration r;
  r.gross_g = stable_gross_g;
  r.implied_core_g = impliedCoreGrams(stable_gross_g, info.nominal_net_g);
  r.net_start_g = netStartGrams(params());
  r.plausible = plausible();
  return r;
}

void SpoolLedger::activate(const ActiveSpool& spool, std::optional<float> current_stable_gross_g) {
  spool_ = spool;
  awaiting_first_weight_ = !current_stable_gross_g.has_value();
  if (current_stable_gross_g.has_value() && isEmpty(*current_stable_gross_g)) {
    last_present_gross_g_ = spool.baseline_gross_g;
    state_ = SpoolState::kRemoved;
    return;
  }
  last_present_gross_g_ = current_stable_gross_g.value_or(spool.baseline_gross_g);
  state_ = SpoolState::kActive;
}

bool SpoolLedger::update(uint32_t id, const char* name, std::optional<float> nominal_net_g,
                         std::optional<float> core_g) {
  if (!hasSpool() || spool_.info.id != id) {
    return false;
  }
  if (name != nullptr && !assignStr(spool_.info.name, name)) {
    return false;
  }
  if (nominal_net_g.has_value()) {
    spool_.info.nominal_net_g = *nominal_net_g;
  }
  if (core_g.has_value()) {
    spool_.info.core_g = (*core_g > 0.0F) ? core_g : std::nullopt;
  }
  return true;
}

bool SpoolLedger::archive(uint32_t id) {
  if (!hasSpool() || spool_.info.id != id) {
    return false;
  }
  state_ = SpoolState::kNone;
  awaiting_first_weight_ = false;
  spool_ = ActiveSpool{};
  last_present_gross_g_ = 0.0F;
  return true;
}

LedgerEvent SpoolLedger::onStableWeight(float gross_g, bool during_print) {
  switch (state_) {
    case SpoolState::kActive: {
      if (awaiting_first_weight_) {
        awaiting_first_weight_ = false;
        if (isEmpty(gross_g)) {
          state_ = SpoolState::kRemoved;
          return LedgerEvent::kRemoved;
        }
        last_present_gross_g_ = gross_g;
        return LedgerEvent::kNone;
      }
      if (isEmpty(gross_g)) {
        state_ = SpoolState::kRemoved;
        return LedgerEvent::kRemoved;
      }
      const float delta = gross_g - last_present_gross_g_;
      // Weight only goes down while printing; any big jump up, or a big drop
      // without printing, means somebody swapped the spool.
      if (delta > config_.jump_g || (!during_print && -delta > config_.jump_g)) {
        state_ = SpoolState::kSuspectNew;
        return LedgerEvent::kSuspectNew;
      }
      last_present_gross_g_ = gross_g;
      return LedgerEvent::kNone;
    }
    case SpoolState::kRemoved:
      if (isEmpty(gross_g)) {
        return LedgerEvent::kNone;
      }
      if (isSameAsLast(gross_g)) {
        state_ = SpoolState::kActive;
        last_present_gross_g_ = gross_g;
        return LedgerEvent::kReturned;
      }
      state_ = SpoolState::kSuspectNew;
      return LedgerEvent::kSuspectNew;
    case SpoolState::kSuspectNew:
      if (isEmpty(gross_g)) {
        state_ = SpoolState::kRemoved;
        return LedgerEvent::kRemoved;
      }
      if (isSameAsLast(gross_g)) {
        state_ = SpoolState::kActive;
        last_present_gross_g_ = gross_g;
        return LedgerEvent::kReturned;
      }
      return LedgerEvent::kNone;
    case SpoolState::kNone:
    case SpoolState::kFinished:
      return LedgerEvent::kNone;
  }
  return LedgerEvent::kNone;
}

LedgerEvent SpoolLedger::onRunout() {
  if (state_ != SpoolState::kActive) {
    return LedgerEvent::kNone;
  }
  state_ = SpoolState::kFinished;
  return LedgerEvent::kFinished;
}

std::optional<float> SpoolLedger::consumedGrams() const {
  if (!hasSpool()) {
    return std::nullopt;
  }
  return fsense::domain::consumedGrams(spool_.baseline_gross_g, last_present_gross_g_);
}

std::optional<float> SpoolLedger::remainingGrams() const {
  if (!hasSpool()) {
    return std::nullopt;
  }
  return fsense::domain::remainingGrams(params(), last_present_gross_g_);
}

float SpoolLedger::remainingToleranceGrams() const {
  if (!hasSpool()) {
    return 0.0F;
  }
  return fsense::domain::remainingToleranceGrams(params(), config_.net_tolerance_pct);
}

bool SpoolLedger::plausible() const {
  if (!hasSpool()) {
    return false;
  }
  if (spool_.info.core_g.has_value()) {
    return isPlausibleCore(*spool_.info.core_g, config_.limits) && netStartGrams(params()) > 0.0F;
  }
  return isPlausibleCore(impliedCoreGrams(spool_.baseline_gross_g, spool_.info.nominal_net_g),
                         config_.limits);
}

}  // namespace fsense::domain
