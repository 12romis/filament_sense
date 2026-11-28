#include "domain/print_tracker.hpp"

#include <cmath>
#include <cstring>

namespace fsense::domain {

void PrintTracker::onPrintStarted(const char* file, std::optional<float> idle_gross_g,
                                  uint32_t now_ms) {
  if (!idle_gross_g.has_value() || !std::isfinite(*idle_gross_g)) {
    phase_ = Phase::kIdle;
    return;
  }
  file_ = {};
  if (file != nullptr && !assignStr(file_, file)) {
    // Too long for the buffer: keep the tail, it holds the distinguishing part.
    const std::size_t len = std::strlen(file);
    assignStr(file_, file + (len - (file_.size() - 1)));
  }
  start_gross_g_ = *idle_gross_g;
  started_ms_ = now_ms;
  phase_ = Phase::kPrinting;
}

void PrintTracker::resume(const char* file, float start_gross_g, uint32_t elapsed_s, uint32_t now_ms) {
  onPrintStarted(file, start_gross_g, now_ms);
  if (phase_ == Phase::kPrinting) started_ms_ = now_ms - elapsed_s * 1000U;  // wraps like the tick does
}

void PrintTracker::onPrintEnded(uint32_t now_ms) {
  if (phase_ != Phase::kPrinting) {
    return;
  }
  ended_ms_ = now_ms;
  phase_ = Phase::kSettling;
}

std::optional<PrintUsage> PrintTracker::onStableWeight(float gross_g, bool during_print,
                                                       uint32_t now_ms) {
  if (phase_ != Phase::kSettling || during_print || (now_ms - ended_ms_) < settle_ms_) {
    return std::nullopt;
  }
  phase_ = Phase::kIdle;
  const float used = start_gross_g_ - gross_g;
  if (used < 0.0F) {
    return std::nullopt;  // heavier than before: spool was swapped, the number is meaningless
  }
  PrintUsage usage;
  usage.file = file_;
  usage.grams = used;
  usage.duration_s = (ended_ms_ - started_ms_) / 1000;
  return usage;
}

}  // namespace fsense::domain
