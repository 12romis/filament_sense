#include "domain/printer_monitor.hpp"

#include <cstdio>
#include <cstring>

namespace fsense::domain {
namespace {

bool eq(const char* a, const char* b) { return std::strcmp(a, b) == 0; }

bool isRunningState(const char* s) { return eq(s, "RUNNING"); }
bool isFinishedState(const char* s) { return eq(s, "FINISH") || eq(s, "FINISHED"); }
bool isPausedState(const char* s) { return eq(s, "PAUSE") || eq(s, "PAUSED"); }
bool isStoppedState(const char* s) {
  return eq(s, "FAILED") || isPausedState(s) || eq(s, "STOPPED") || eq(s, "ERROR");
}

template <std::size_t N>
const char* nonEmpty(const std::optional<FixedStr<N>>& v) {
  return (v.has_value() && (*v)[0] != '\0') ? v->data() : nullptr;
}

// FixedStr copy that truncates instead of failing (names from the printer can be long).
template <std::size_t N>
void copyTrunc(FixedStr<N>& dst, const char* src) {
  std::snprintf(dst.data(), N, "%s", src != nullptr ? src : "");
}

}  // namespace

bool PrinterMonitor::isRunning() const {
  return telemetry_.valid && isRunningState(telemetry_.gcode_state.data());
}

bool PrinterMonitor::printActive() const {
  const char* s = telemetry_.gcode_state.data();
  return telemetry_.valid && (isRunningState(s) || isPausedState(s) || eq(s, "PREPARE"));
}

MonitorUpdate PrinterMonitor::apply(const BambuReport& r) {
  MonitorUpdate update;
  const char* gcode_file = nonEmpty(r.gcode_file);
  const char* subtask = nonEmpty(r.subtask_name);
  const char* state = nonEmpty(r.gcode_state);

  // gcode_file carries ".3mf" but is empty in FINISH/IDLE; subtask_name persists but lacks it.
  FixedStr<96> raw_for_url{};
  if (gcode_file != nullptr) {
    copyTrunc(raw_for_url, gcode_file);
  } else if (subtask != nullptr) {
    const std::size_t len = std::strlen(subtask);
    const bool has_ext = len > 4 && eq(subtask + len - 4, ".3mf");
    std::snprintf(raw_for_url.data(), raw_for_url.size(), has_ext ? "%s" : "%s.3mf", subtask);
  }

  const char* file_name = gcode_file != nullptr ? gcode_file
                          : subtask != nullptr  ? subtask
                          : last_file_name_[0] != '\0' ? last_file_name_.data()
                                                       : "unknown";
  FixedStr<96> file_copy{};
  copyTrunc(file_copy, file_name);
  last_file_name_ = file_copy;
  if (raw_for_url[0] != '\0') last_raw_gcode_file_ = raw_for_url;

  PrinterTelemetry& t = telemetry_;
  if (r.nozzle_temp) { t.nozzle_temp = *r.nozzle_temp; t.has_nozzle = true; }
  if (r.nozzle_target) t.nozzle_target = *r.nozzle_target;
  if (r.bed_temp) { t.bed_temp = *r.bed_temp; t.has_bed = true; }
  if (r.bed_target) t.bed_target = *r.bed_target;
  if (r.mc_percent) t.mc_percent = *r.mc_percent;
  if (r.mc_remaining_min) t.mc_remaining_min = *r.mc_remaining_min;
  if (r.layer_num) t.layer_num = *r.layer_num;
  if (r.total_layers) t.total_layers = *r.total_layers;

  if (r.hw_switch_state) {
    const bool active = printActive() || (state != nullptr && (isRunningState(state) || isPausedState(state)));
    if (t.hw_switch_state == 1 && *r.hw_switch_state == 0 && active) {
      update.runout = true;
    }
    t.hw_switch_state = *r.hw_switch_state;
  }
  if (state != nullptr) {
    copyTrunc(t.gcode_state, state);
    if (isRunningState(state)) t.print_error = 0;
  }
  t.file_name = file_copy;
  t.valid = true;

  const char* result = nonEmpty(r.result);
  const char* command = nonEmpty(r.command);
  const char* param = nonEmpty(r.param);
  if (result != nullptr && command != nullptr && eq(command, "project_file") && eq(result, "success") &&
      param != nullptr) {
    const char* seq = nonEmpty(r.sequence_id);
    if (seq == nullptr || !eq(seq, kOwnProjectFileSeq)) {
      copyTrunc(last_project_param_, param);
    }
    if (subtask != nullptr) {
      LearnedFile learned;
      copyTrunc(learned.subtask, subtask);
      copyTrunc(learned.param, param);
      copyTrunc(learned.url, nonEmpty(r.url));
      update.learned = learned;
    }
  }
  const int32_t print_error = r.print_error.value_or(0);
  if (print_error != 0) t.print_error = print_error;

  if (state == nullptr) return update;
  if (!initial_state_seen_) {
    copyTrunc(last_state_, state);
    initial_state_seen_ = true;
    if (isRunningState(state) || isPausedState(state)) {
      FixedStr<96> file{};
      copyTrunc(file, file_name);
      update.active_at_start = file;
    }
    return update;
  }
  if (eq(last_state_.data(), state)) return update;

  const char* prev = last_state_.data();
  // Resuming from PAUSE is not a new print.
  const bool became_running = isRunningState(state) && !isRunningState(prev) && !isPausedState(prev);
  const bool became_finished = isFinishedState(state) && !isFinishedState(prev);
  const bool became_stopped = isStoppedState(state) && !isStoppedState(prev);

  if (became_running || became_finished || became_stopped) {
    PrintEvent ev;
    copyTrunc(ev.file, file_name);
    if (became_running) {
      ev.type = PrintEventType::kStarted;
    } else if (became_finished) {
      ev.type = PrintEventType::kFinished;
    } else {
      ev.type = isPausedState(state) ? PrintEventType::kPaused : PrintEventType::kStopped;
      if (print_error != 0) {
        std::snprintf(ev.reason.data(), ev.reason.size(), "print_error=%ld", static_cast<long>(print_error));
      } else {
        std::snprintf(ev.reason.data(), ev.reason.size(), "state=%s", state);
      }
    }
    update.print = ev;
  }
  copyTrunc(last_state_, state);
  return update;
}

}  // namespace fsense::domain
