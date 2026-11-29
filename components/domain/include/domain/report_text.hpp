#pragma once

// Telegram message texts (Ukrainian), ported from StatusReport / buildPrintEventMessage.
// All functions write a NUL-terminated string and return its length (truncated to cap - 1).

#include <cstddef>
#include <cstdint>
#include <optional>

#include "domain/alert_policy.hpp"
#include "domain/power_policy.hpp"
#include "domain/print_tracker.hpp"
#include "domain/printer_monitor.hpp"
#include "domain/spool_ledger.hpp"

namespace fsense::domain {

struct StatusTextInput {
  SpoolState spool_state = SpoolState::kNone;
  const char* spool_name = "";
  std::optional<float> remaining_g;
  float tolerance_g = 0.0F;
  std::optional<float> gross_g;
  float baseline_g = 0.0F;
  const char* since_local = nullptr;  // registration time, already formatted in local time
  uint32_t elapsed_s = 0;             // 0 = unknown
  bool env_valid = false;
  float temp_c = 0.0F;
  float humidity_pct = 0.0F;
  float pressure_hpa = 0.0F;
  // Power station (F8): line shown only when a recent reading exists.
  std::optional<PowerReading> power;
  bool power_on_battery = false;
  uint32_t power_runtime_min = 0;  // 0 = unknown / nothing drawn
};

std::size_t formatStatus(char* buf, std::size_t cap, const StatusTextInput& in);

// planned_min <= 0: no planned time line.
std::size_t formatPrintEvent(char* buf, std::size_t cap, const PrintEvent& event, int32_t planned_min);

std::size_t formatWeightAlert(char* buf, std::size_t cap, WeightAlert level, float threshold_g);
std::size_t formatHumidityAlert(char* buf, std::size_t cap, HumidityLevel level, float humidity_pct);
std::size_t formatSpoolFinished(char* buf, std::size_t cap, const char* spool_name);
std::size_t formatSuspectNew(char* buf, std::size_t cap, float gross_g);
std::size_t formatPrintUsage(char* buf, std::size_t cap, const PrintUsage& usage);
// print_remaining_min < 0: not printing.
std::size_t formatPowerEvent(char* buf, std::size_t cap, const PowerEvent& event, int32_t print_remaining_min);

}  // namespace fsense::domain
