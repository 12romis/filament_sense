#pragma once

// Filament used per print: idle weight before the print vs settled weight after it.
// Readings during the print are skewed by filament tension (refactor plan §2.2).

#include <cstdint>
#include <optional>

#include "domain/fixed_string.hpp"

namespace fsense::domain {

struct PrintUsage {
  FixedStr<96> file{};
  float grams = 0.0F;
  uint32_t duration_s = 0;
};

class PrintTracker {
 public:
  explicit PrintTracker(uint32_t settle_ms = 30000) : settle_ms_(settle_ms) {}

  // idle_gross_g: last stable weight taken while the printer was idle.
  void onPrintStarted(const char* file, std::optional<float> idle_gross_g, uint32_t now_ms);
  void onPrintEnded(uint32_t now_ms);
  // Continue a print that started before a reboot, from the persisted idle weight.
  void resume(const char* file, float start_gross_g, uint32_t elapsed_s, uint32_t now_ms);
  void cancel() { phase_ = Phase::kIdle; }  // e.g. spool swapped mid-print

  std::optional<PrintUsage> onStableWeight(float gross_g, bool during_print, uint32_t now_ms);

  bool tracking() const { return phase_ != Phase::kIdle; }
  bool printing() const { return phase_ == Phase::kPrinting; }
  const FixedStr<96>& file() const { return file_; }
  float startGross() const { return start_gross_g_; }

 private:
  enum class Phase : uint8_t { kIdle, kPrinting, kSettling };

  uint32_t settle_ms_;
  Phase phase_ = Phase::kIdle;
  FixedStr<96> file_{};
  float start_gross_g_ = 0.0F;
  uint32_t started_ms_ = 0;
  uint32_t ended_ms_ = 0;
};

}  // namespace fsense::domain
