#pragma once

// Bambu P1S state tracking ported from the Arduino BambuMqttListener::handleMessage:
// telemetry cache, print start/finish/stop events, learned reprint files, filament runout.
// Input is an already-parsed report (bambu_codec), so this stays pure and host-tested.

#include <cstdint>
#include <optional>

#include "domain/fixed_string.hpp"

namespace fsense::domain {

// Fields present in one push_status / command echo; absent fields stay nullopt.
struct BambuReport {
  std::optional<FixedStr<24>> gcode_state;
  std::optional<FixedStr<96>> gcode_file;
  std::optional<FixedStr<96>> subtask_name;
  std::optional<float> nozzle_temp;
  std::optional<float> nozzle_target;
  std::optional<float> bed_temp;
  std::optional<float> bed_target;
  std::optional<int32_t> mc_percent;
  std::optional<int32_t> mc_remaining_min;
  std::optional<int32_t> layer_num;
  std::optional<int32_t> total_layers;
  std::optional<int32_t> print_error;
  std::optional<int32_t> hw_switch_state;
  std::optional<FixedStr<24>> command;
  std::optional<FixedStr<24>> result;
  std::optional<FixedStr<24>> sequence_id;
  std::optional<FixedStr<48>> param;
  std::optional<FixedStr<160>> url;
};

struct PrinterTelemetry {
  bool valid = false;
  FixedStr<24> gcode_state{};
  FixedStr<96> file_name{};
  float nozzle_temp = 0.0F;
  float nozzle_target = 0.0F;
  float bed_temp = 0.0F;
  float bed_target = 0.0F;
  bool has_nozzle = false;
  bool has_bed = false;
  int32_t mc_percent = 0;
  int32_t mc_remaining_min = 0;
  int32_t layer_num = 0;
  int32_t total_layers = 0;
  int32_t print_error = 0;
  int32_t hw_switch_state = -1;  // -1 unknown, 0 no filament at extruder entry, 1 present
};

enum class PrintEventType : uint8_t { kStarted, kFinished, kStopped, kPaused };

struct PrintEvent {
  PrintEventType type = PrintEventType::kStarted;
  FixedStr<96> file{};
  FixedStr<48> reason{};
};

struct LearnedFile {
  FixedStr<96> subtask{};
  FixedStr<48> param{};
  FixedStr<160> url{};
};

struct MonitorUpdate {
  std::optional<PrintEvent> print;
  std::optional<LearnedFile> learned;
  bool runout = false;  // extruder sensor lost filament while a print was active
  // First report after boot shows a print already running/paused (we restarted mid-print).
  std::optional<FixedStr<96>> active_at_start;
};

// Our own project_file commands use this sequence_id so their echo does not overwrite
// the plate parameter learned from Bambu Studio.
inline constexpr const char* kOwnProjectFileSeq = "1";

class PrinterMonitor {
 public:
  MonitorUpdate apply(const BambuReport& report);

  const PrinterTelemetry& telemetry() const { return telemetry_; }

  bool isRunning() const;     // commands that move the toolhead are refused
  bool printActive() const;   // RUNNING, PAUSE or PREPARE: weight is skewed by filament tension

  const char* lastGcodeFile() const { return last_raw_gcode_file_.data(); }  // "x.3mf" for reprint
  const char* lastProjectParam() const { return last_project_param_.data(); }

 private:
  PrinterTelemetry telemetry_{};
  FixedStr<24> last_state_{};
  FixedStr<96> last_file_name_{};
  FixedStr<96> last_raw_gcode_file_{};
  FixedStr<48> last_project_param_{};
  bool initial_state_seen_ = false;
};

}  // namespace fsense::domain
