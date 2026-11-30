#include "app_core/app_core.hpp"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>

#include "bambu_codec/bambu_codec.hpp"
#include "config_json/config_json.hpp"
#include "domain/config_keys.hpp"
#include "domain/report_text.hpp"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "protocol/evt_frame.hpp"

namespace fsense::services {
namespace {

constexpr const char* kTag = "fs.app";
constexpr UBaseType_t kPriority = 5;
constexpr uint32_t kLoopWaitMs = 50;
constexpr uint32_t kNewSpoolTimeoutMs = 15000;
constexpr uint32_t kReprintPostHeatDelayMs = 3000;
constexpr int kHeatStartC = 25;
constexpr std::size_t kFilesNamesCap = 1200;
constexpr std::size_t kFilesUrlsCap = 1800;
constexpr std::size_t kBleFilesLimit = 480;  // contract v2: responses stay well under 2 KB
constexpr uint32_t kStateMinIntervalMs = 500;
constexpr uint32_t kStateHeartbeatMs = 60000;
constexpr uint32_t kPrinterMinIntervalMs = 2000;
constexpr float kMaxZeroSpreadG = 3.0F;
constexpr int32_t kMaxSpreadUncalibrated = 1000;
constexpr std::size_t kStateCompareBytes = 36;  // device_ts and uptime_s change every second

const char* spoolStateName(domain::SpoolState s) {
  switch (s) {
    case domain::SpoolState::kNone: return "none";
    case domain::SpoolState::kActive: return "active";
    case domain::SpoolState::kRemoved: return "removed";
    case domain::SpoolState::kSuspectNew: return "suspect_new";
    case domain::SpoolState::kFinished: return "finished";
  }
  return "unknown";
}

double d(float v) { return static_cast<double>(v); }

domain::LedgerConfig ledgerConfig(const domain::DeviceConfig& c) {
  domain::LedgerConfig lc;
  lc.limits.core_min_g = c.scale.core_min_g;
  lc.limits.core_max_g = c.scale.core_max_g;
  lc.net_tolerance_pct = c.scale.net_tolerance_pct;
  return lc;
}

domain::WeightAlertConfig weightAlertConfig(const domain::DeviceConfig& c) {
  return domain::WeightAlertConfig{c.alerts.warn_g, c.alerts.crit_g, c.alerts.hyst_g};
}

domain::HumidityAlertConfig humidityAlertConfig(const domain::DeviceConfig& c) {
  domain::HumidityAlertConfig hc;
  hc.warn_pct = c.alerts.hum_warn_pct;
  hc.crit_pct = c.alerts.hum_crit_pct;
  return hc;
}

}  // namespace

// ---------------------------------------------------------------------------- lifecycle

esp_err_t AppCore::start(const Deps& deps, const domain::DeviceConfig& config) {
  if (task_ != nullptr) return ESP_ERR_INVALID_STATE;
  d_ = deps;
  config_ = config;
  ledger_.configure(ledgerConfig(config_));
  history_period_s_ = config_.scale.history_period_s;
  weight_alerts_.configure(weightAlertConfig(config_));
  humidity_alerts_.configure(humidityAlertConfig(config_));
  applyPowerConfig();

  domain::ActiveSpool spool;
  if (d_.store->loadSpool(spool) == ESP_OK) {
    ledger_.activate(spool, std::nullopt);  // first stable reading is taken as the current weight
    uint8_t mask = 0;
    if (d_.store->loadAlertMask(mask) == ESP_OK) weight_alerts_.restore(mask);
    ESP_LOGI(kTag, "spool restored: \"%s\" nominal=%.0f g", spool.info.name.data(), d(spool.info.nominal_net_g));
  }
  loadFiles();

  events_ = xQueueCreateStatic(kEventDepth, sizeof(Event), events_storage_, &events_buf_);
  reports_ = xQueueCreateStatic(kReportDepth, sizeof(domain::BambuReport), reports_storage_, &reports_buf_);
  task_ = xTaskCreateStatic(&AppCore::taskEntry, "app_core", kStackBytes, this, kPriority, stack_, &task_buf_);
  return task_ != nullptr ? ESP_OK : ESP_FAIL;
}

void AppCore::taskEntry(void* arg) { static_cast<AppCore*>(arg)->run(); }

uint32_t AppCore::nowMs() const { return pdTICKS_TO_MS(xTaskGetTickCount()); }

void AppCore::run() {
  esp_task_wdt_add(nullptr);
  auto ev = std::make_unique<Event>();
  for (;;) {
    esp_task_wdt_reset();
    if (xQueueReceive(events_, ev.get(), pdMS_TO_TICKS(kLoopWaitMs)) == pdTRUE) {
      handleEvent(*ev);
    }
    while (xQueueReceive(reports_, &report_, 0) == pdTRUE) {
      handleReport(report_, nowMs());
    }
    const uint32_t now = nowMs();
    tickPending(now);
    tickPower(now);
    tickPrinter(now);
    recordHistory(now);
    publishState(now, false);
    publishPrinter(now);
    publishPower(now);
  }
}

void AppCore::post(const Event& ev) {
  if (events_ == nullptr || xQueueSend(events_, &ev, 0) != pdTRUE) {
    ESP_LOGW(kTag, "event queue full, event %d dropped", static_cast<int>(ev.type));
  }
}

bool AppCore::call(const Command& cmd, CommandResult& out, QueueHandle_t reply, uint32_t timeout_ms) {
  if (events_ == nullptr || reply == nullptr) return false;
  xQueueReset(reply);
  auto ev = std::make_unique<Event>();
  ev->type = EventType::kCommand;
  ev->cmd = cmd;
  ev->reply = reply;
  if (xQueueSend(events_, ev.get(), pdMS_TO_TICKS(100)) != pdTRUE) {
    out = CommandResult{};
    out.err = "queue_full";
    return true;
  }
  return xQueueReceive(reply, &out, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

// Callbacks run in other tasks: copy and enqueue only.
void AppCore::onStableWeight(float stable_g, uint32_t now_ms, void* ctx) {
  Event ev;
  ev.type = EventType::kWeight;
  ev.a = stable_g;
  ev.t = now_ms;
  static_cast<AppCore*>(ctx)->post(ev);
}

void AppCore::onEnv(float temp_c, float humidity_pct, float pressure_hpa, void* ctx) {
  Event ev;
  ev.type = EventType::kEnv;
  ev.a = temp_c;
  ev.b = humidity_pct;
  ev.c = pressure_hpa;
  static_cast<AppCore*>(ctx)->post(ev);
}

void AppCore::onButton(std::size_t index, drivers::ButtonEvent event, void* ctx) {
  Event ev;
  ev.type = EventType::kButton;
  ev.index = static_cast<uint8_t>(index);
  ev.flag = event == drivers::ButtonEvent::kLongPress;
  static_cast<AppCore*>(ctx)->post(ev);
}

void AppCore::onWifiLink(bool up, void* ctx) {
  Event ev;
  ev.type = EventType::kWifiLink;
  ev.flag = up;
  static_cast<AppCore*>(ctx)->post(ev);
}

void AppCore::onPowerReading(const domain::PowerReading& reading, void* ctx) {
  Event ev;
  ev.type = EventType::kPower;
  ev.power = reading;
  static_cast<AppCore*>(ctx)->post(ev);
}

void AppCore::onBambuLink(bool up, void* ctx) {
  Event ev;
  ev.type = EventType::kBambuLink;
  ev.flag = up;
  static_cast<AppCore*>(ctx)->post(ev);
}

void AppCore::onBambuReport(const domain::BambuReport& report, void* ctx) {
  auto* self = static_cast<AppCore*>(ctx);
  if (self->reports_ == nullptr || xQueueSend(self->reports_, &report, 0) != pdTRUE) {
    ESP_LOGW(kTag, "printer report dropped");
  }
}

// ---------------------------------------------------------------------------- events

void AppCore::handleEvent(const Event& ev) {
  const uint32_t now = nowMs();
  switch (ev.type) {
    case EventType::kWeight:
      handleStableWeight(ev.a, ev.t);
      break;
    case EventType::kEnv:
      handleEnv(ev.a, ev.b, ev.c, now);
      break;
    case EventType::kButton:
      // Button 2 (GPIO19) short press = manual report, as on the Arduino build.
      // Button 1 (GPIO18) long press = BLE pairing window (F4).
      if (ev.index == 1 && !ev.flag) {
        cmdManualReport();
      } else if (ev.index == 0 && ev.flag) {
        ESP_LOGI(kTag, "pairing window requested (BLE arrives in F4)");
      }
      break;
    case EventType::kWifiLink:
      wifi_link_ = ev.flag;
      d_.notifier->setNetworkUp(ev.flag);
      break;
    case EventType::kBambuLink:
      printer_link_ = ev.flag;
      ESP_LOGI(kTag, "printer link %s", ev.flag ? "up" : "down");
      if (!ev.flag && printer_state_ != PrinterCmdState::kIdle) {
        ESP_LOGW(kTag, "printer offline, heating sequence aborted");
        printer_state_ = PrinterCmdState::kIdle;
        reprint_after_heat_ = false;
      }
      break;
    case EventType::kCommand:
      handleCommand(ev.cmd, ev.reply, now);
      break;
    case EventType::kPower:
      handlePower(ev.power, now);
      break;
  }
}

// ---------------------------------------------------------------------------- power station (F8)

void AppCore::applyPowerConfig() {
  domain::PowerPolicyConfig pc;
  pc.capacity_wh = config_.power.capacity_wh;
  pc.soc_warn = static_cast<uint8_t>(config_.power.soc_warn);
  pc.soc_crit = static_cast<uint8_t>(config_.power.soc_crit);
  pc.outage_delay_ms = static_cast<uint32_t>(config_.power.outage_delay_s) * 1000U;
  pc.link_lost_ms = std::max<uint32_t>(600000U, static_cast<uint32_t>(config_.bluetti.poll_s) * 3000U);
  power_.configure(pc);
  if (d_.bluetti != nullptr) {
    d_.bluetti->setPollSeconds(config_.bluetti.poll_s);
    d_.bluetti->setEnabled(config_.bluetti.enabled);
  }
}

void AppCore::handlePower(const domain::PowerReading& r, uint32_t now_ms) {
  if (const auto event = power_.onReading(r, now_ms); event.has_value()) reportPowerEvent(*event);
  maybePauseForPower(r);
  power_dirty_ = true;
}

// On battery a print that will not make it is better paused than half-done in the dark:
// the printer holds the part and resumes from its own screen once power is back.
void AppCore::maybePauseForPower(const domain::PowerReading& r) {
  if (!power_.onBattery()) {
    paused_for_power_ = false;
    return;
  }
  const uint16_t limit = config_.power.pause_print_soc;
  if (limit == 0 || paused_for_power_ || r.soc > limit || !printer_link_) return;
  const domain::PrinterTelemetry& t = monitor_.telemetry();
  if (!t.valid || std::strcmp(t.gcode_state.data(), "RUNNING") != 0) return;
  char json[96];
  if (bambu::buildPausePrint(json, sizeof(json)) == 0 || !d_.bambu->publish(json)) return;
  paused_for_power_ = true;
  char header[160];
  std::snprintf(header, sizeof(header), "⏸ Друк поставлено на паузу: заряд станції %u %%, світла немає", r.soc);
  ESP_LOGW(kTag, "%s", header);
  notify(header);
  emit("{\"evt\":\"power\",\"type\":\"print_paused\",\"soc\":%u,\"out_w\":%u,\"runtime_min\":0,"
       "\"duration_s\":0,\"soc_used\":0}",
       r.soc, static_cast<unsigned>(r.outW()));
}

void AppCore::tickPower(uint32_t now_ms) {
  if (const auto event = power_.onTick(now_ms); event.has_value()) reportPowerEvent(*event);
}

void AppCore::reportPowerEvent(const domain::PowerEvent& e) {
  const domain::PrinterTelemetry& t = monitor_.telemetry();
  const int32_t print_left = monitor_.printActive() && t.valid ? t.mc_remaining_min : -1;
  char header[256];
  domain::formatPowerEvent(header, sizeof(header), e, print_left);
  ESP_LOGI(kTag, "%s", header);
  if (e.type == domain::PowerEventType::kOutageStarted || e.type == domain::PowerEventType::kOutageEnded) {
    recordPower(nowMs());
  }
  notify(header);
  static const char* const kTypes[] = {"outage_started", "outage_ended", "soc_warn", "soc_crit",
                                       "fully_charged",  "link_lost",    "link_restored"};
  emit("{\"evt\":\"power\",\"type\":\"%s\",\"soc\":%u,\"out_w\":%u,\"runtime_min\":%lu,\"duration_s\":%lu,"
       "\"soc_used\":%u}",
       kTypes[static_cast<int>(e.type)], e.soc, static_cast<unsigned>(e.out_w),
       static_cast<unsigned long>(e.runtime_min), static_cast<unsigned long>(e.duration_s), e.soc_used);
}

void AppCore::handleStableWeight(float gross_g, uint32_t now_ms) {
  if (pending_new_spool_) {
    finishNewSpool(gross_g);
  }

  const bool during_print = monitor_.printActive();
  if (!during_print) {
    has_idle_weight_ = true;
    last_idle_gross_g_ = gross_g;
  }

  switch (ledger_.onStableWeight(gross_g, during_print)) {
    case domain::LedgerEvent::kRemoved:
      ESP_LOGI(kTag, "spool removed from the scale");
      cancelTracking();
      emit("{\"evt\":\"spool_removed\",\"gross\":%.1f}", d(gross_g));
      break;
    case domain::LedgerEvent::kReturned:
      ESP_LOGI(kTag, "spool returned (%.1f g)", d(gross_g));
      emit("{\"evt\":\"spool_returned\",\"gross\":%.1f,\"spool_id\":%lu}", d(gross_g),
           static_cast<unsigned long>(ledger_.spool().info.id));
      break;
    case domain::LedgerEvent::kSuspectNew:
      ESP_LOGI(kTag, "different weight on the scale: %.1f g", d(gross_g));
      cancelTracking();
      emit("{\"evt\":\"suspect_new\",\"gross\":%.1f,\"delta\":%.1f}", d(gross_g),
           d(gross_g - ledger_.lastPresentGross()));
      domain::formatSuspectNew(text_, sizeof(text_), gross_g);
      d_.notifier->send(text_);
      break;
    default:
      break;
  }

  const auto remaining = ledger_.remainingGrams();
  const domain::WeightAlert alert = weight_alerts_.evaluate(
      remaining.value_or(NAN), ledger_.state() == domain::SpoolState::kActive);
  if (alert != domain::WeightAlert::kNone) {
    const float threshold = alert == domain::WeightAlert::kCrit ? config_.alerts.crit_g : config_.alerts.warn_g;
    char header[96];
    domain::formatWeightAlert(header, sizeof(header), alert, threshold);
    notify(header);
    emit("{\"evt\":\"threshold\",\"level\":\"%s\",\"remaining\":%.1f}",
         alert == domain::WeightAlert::kCrit ? "crit" : "warn", d(remaining.value_or(0.0F)));
  }
  persistAlerts();

  if (const auto usage = tracker_.onStableWeight(gross_g, during_print, now_ms); usage.has_value()) {
    domain::formatPrintUsage(text_, sizeof(text_), *usage);
    ESP_LOGI(kTag, "%s", text_);
    d_.notifier->send(text_);
  }
}

void AppCore::handleEnv(float, float humidity_pct, float, uint32_t now_ms) {
  if (const auto level = humidity_alerts_.evaluate(humidity_pct, now_ms); level.has_value()) {
    domain::formatHumidityAlert(text_, sizeof(text_), *level, humidity_pct);
    ESP_LOGI(kTag, "%s", text_);
    d_.notifier->send(text_);
    emit("{\"evt\":\"humidity\",\"level\":\"%s\",\"h\":%.1f}",
         *level == domain::HumidityLevel::kCrit ? "crit" : *level == domain::HumidityLevel::kWarn ? "warn" : "ok",
         d(humidity_pct));
  }
}

void AppCore::cancelTracking() {
  if (tracker_.tracking()) d_.store->clearPrintStart();
  tracker_.cancel();
}

void AppCore::persistPrintStart() {
  if (!tracker_.printing()) {
    d_.store->clearPrintStart();  // no idle weight before this print: nothing to resume
    return;
  }
  platform::ConfigStore::PrintStart start{};
  std::snprintf(start.file, sizeof(start.file), "%s", tracker_.file().data());
  start.start_gross_g = tracker_.startGross();
  start.start_epoch = platform::TimeService::nowEpoch();
  if (d_.store->savePrintStart(start) != ESP_OK) ESP_LOGW(kTag, "print start not persisted");
}

// Restarted mid-print (power cut, update): pick up the idle weight saved when it started.
void AppCore::resumeTracking(const char* file, uint32_t now_ms) {
  platform::ConfigStore::PrintStart start{};
  if (d_.store->loadPrintStart(start) != ESP_OK) {
    ESP_LOGI(kTag, "print in progress, no saved start: usage will not be reported");
    return;
  }
  domain::PrintTracker probe;
  probe.onPrintStarted(file, start.start_gross_g, 0);  // normalises the name the same way
  if (std::strcmp(probe.file().data(), start.file) != 0) {
    ESP_LOGI(kTag, "print in progress is not the saved one: usage will not be reported");
    d_.store->clearPrintStart();
    return;
  }
  const uint32_t now_epoch = platform::TimeService::nowEpoch();
  const uint32_t elapsed =
      (start.start_epoch != 0 && now_epoch > start.start_epoch) ? now_epoch - start.start_epoch : 0;
  tracker_.resume(file, start.start_gross_g, elapsed, now_ms);
  ESP_LOGI(kTag, "resumed print tracking: %s, start %.1f g, %lu s ago", start.file, d(start.start_gross_g),
           static_cast<unsigned long>(elapsed));
}

void AppCore::handleReport(const domain::BambuReport& report, uint32_t now_ms) {
  const domain::MonitorUpdate u = monitor_.apply(report);
  printer_dirty_ = true;

  if (u.learned.has_value() &&
      files_.learn(u.learned->subtask.data(), u.learned->param.data(), u.learned->url.data())) {
    ESP_LOGI(kTag, "file learned: %s", files_.name(0));
    persistFiles();
  }

  if (u.active_at_start.has_value()) resumeTracking(u.active_at_start->data(), now_ms);

  if (u.print.has_value()) {
    const domain::PrintEvent& e = *u.print;
    switch (e.type) {
      case domain::PrintEventType::kStarted:
        tracker_.onPrintStarted(e.file.data(),
                                has_idle_weight_ ? std::optional<float>(last_idle_gross_g_) : std::nullopt, now_ms);
        persistPrintStart();
        break;
      case domain::PrintEventType::kFinished:
      case domain::PrintEventType::kStopped:
        tracker_.onPrintEnded(now_ms);
        d_.store->clearPrintStart();
        break;
      case domain::PrintEventType::kPaused:
        break;  // the print continues after resume
    }
    char header[256];
    const int32_t planned = e.type == domain::PrintEventType::kStarted ? monitor_.telemetry().mc_remaining_min : 0;
    domain::formatPrintEvent(header, sizeof(header), e, planned);
    ESP_LOGI(kTag, "%s", header);
    notify(header);
    static const char* const kTypes[] = {"started", "finished", "stopped", "paused"};
    char file[200];
    char reason[100];
    protocol::jsonEscape(e.file.data(), file, sizeof(file));
    protocol::jsonEscape(e.reason.data(), reason, sizeof(reason));
    emit("{\"evt\":\"print\",\"type\":\"%s\",\"file\":\"%s\",\"reason\":\"%s\"}",
         kTypes[static_cast<int>(e.type)], file, reason);
  }

  if (u.runout && ledger_.onRunout() == domain::LedgerEvent::kFinished) {
    domain::formatSpoolFinished(text_, sizeof(text_), ledger_.spool().info.name.data());
    ESP_LOGI(kTag, "%s", text_);
    d_.notifier->send(text_);
    emit("{\"evt\":\"spool_finished\",\"spool_id\":%lu}", static_cast<unsigned long>(ledger_.spool().info.id));
  }
}

// ---------------------------------------------------------------------------- commands

void AppCore::reply(QueueHandle_t q) {
  if (q != nullptr) xQueueOverwrite(q, &result_);
}

void AppCore::fail(const char* code, const char* fmt, ...) {
  result_ = CommandResult{};
  result_.ok = false;
  result_.err = code;
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(result_.msg, sizeof(result_.msg), fmt, args);
  va_end(args);
}

void AppCore::succeed(const char* res_json, const char* fmt, ...) {
  result_ = CommandResult{};
  result_.ok = true;
  std::snprintf(result_.res, sizeof(result_.res), "%s", res_json != nullptr ? res_json : "{}");
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(result_.msg, sizeof(result_.msg), fmt, args);
  va_end(args);
}

void AppCore::handleCommand(const Command& cmd, QueueHandle_t q, uint32_t now_ms) {
  switch (cmd.type) {
    case CommandType::kStatus: cmdStatus(); break;
    case CommandType::kManualReport: cmdManualReport(); break;
    case CommandType::kBluettiStatus: cmdBluettiStatus(cmd.int_arg == 1); break;
    case CommandType::kNewSpool:
      cmdNewSpool(cmd, q, now_ms);
      if (pending_new_spool_) return;  // answered once a stable reading arrives
      break;
    case CommandType::kActivateSpool: cmdActivateSpool(cmd); break;
    case CommandType::kUpdateSpool: cmdUpdateSpool(cmd); break;
    case CommandType::kArchiveSpool: cmdArchiveSpool(cmd); break;
    case CommandType::kSetConfigKey: cmdSetConfigKey(cmd); break;
    case CommandType::kGetPrinterStatus: cmdGetPrinterStatus(); break;
    case CommandType::kHeatBed: cmdHeatBed(cmd.int_arg, now_ms); break;
    case CommandType::kHeatNozzle: cmdHeatNozzle(cmd.int_arg); break;
    case CommandType::kPrinterCancel:
      printer_state_ = PrinterCmdState::kIdle;
      reprint_after_heat_ = false;
      succeed("{}", "printer command sequence cancelled");
      break;
    case CommandType::kReprint: cmdReprint(cmd.text, cmd.int_arg2, now_ms); break;
    case CommandType::kLoadFilament: cmdLoadFilament(cmd.int_arg); break;
    case CommandType::kUnloadFilament: cmdUnloadFilament(); break;
    case CommandType::kListFiles: cmdListFiles(); break;
    case CommandType::kGetState:
      publishState(now_ms, true);
      succeed("{}", "%s", "");
      break;
    case CommandType::kGetConfig: cmdGetConfig(); break;
    case CommandType::kSetConfig: cmdSetConfig(cmd.payload); break;
    case CommandType::kCalibGet: cmdCalibGet(); break;
    case CommandType::kCalibZero: cmdCalibZero(); break;
    case CommandType::kCalibKnown: cmdCalibKnown(cmd.grams); break;
    case CommandType::kFactoryReset: cmdFactoryReset(cmd.text); break;
  }
  reply(q);
}

std::size_t AppCore::formatStatusText(char* buf, std::size_t cap) const {
  const SensorSnapshot s = d_.sensors->snapshot();
  domain::StatusTextInput in;
  in.spool_state = ledger_.state();
  char since[24] = {};
  if (ledger_.hasSpool()) {
    const domain::ActiveSpool& sp = ledger_.spool();
    in.spool_name = sp.info.name.data();
    in.remaining_g = ledger_.remainingGrams();
    in.tolerance_g = ledger_.remainingToleranceGrams();
    in.baseline_g = sp.baseline_gross_g;
    const uint32_t now = platform::TimeService::nowEpoch();
    if (sp.baseline_ts > 0 && now > sp.baseline_ts) {
      in.elapsed_s = now - sp.baseline_ts;
      platform::TimeService::formatLocal(sp.baseline_ts, since, sizeof(since));
      in.since_local = since;
    }
  }
  if (s.weight_valid) in.gross_g = s.stable ? s.stable_g : s.filtered_g;
  in.env_valid = s.env_ok;
  in.temp_c = s.temp_c;
  in.humidity_pct = s.humidity_pct;
  in.pressure_hpa = s.pressure_hpa;
  if (power_.hasReading()) {
    in.power = power_.last();
    in.power_on_battery = power_.onBattery();
    in.power_runtime_min = power_.runtimeMinutes();
  }
  return domain::formatStatus(buf, cap, in);
}

void AppCore::notify(const char* header) {
  const std::size_t n = std::snprintf(text_, sizeof(text_), "%s\n\n", header);
  if (n < sizeof(text_)) formatStatusText(text_ + n, sizeof(text_) - n);
  d_.notifier->send(text_);
}

void AppCore::cmdStatus() {
  const SensorSnapshot s = d_.sensors->snapshot();
  const auto remaining = ledger_.remainingGrams();
  char res[sizeof(result_.res)];
  std::snprintf(res, sizeof(res),
                "{\"spool_state\":\"%s\",\"spool_id\":%lu,\"remaining\":%.1f,\"tol\":%.0f,\"plausible\":%s,"
                "\"gross\":%.1f,\"stable\":%s,\"env\":%s,\"t\":%.2f,\"h\":%.1f,\"p\":%.1f,"
                "\"wifi\":%s,\"printer\":%s,\"time_synced\":%s,\"tg_sent\":%lu,\"tg_failed\":%lu}",
                spoolStateName(ledger_.state()),
                static_cast<unsigned long>(ledger_.hasSpool() ? ledger_.spool().info.id : 0),
                d(remaining.value_or(0.0F)), d(ledger_.remainingToleranceGrams()),
                ledger_.plausible() ? "true" : "false", d(s.weight_valid ? s.filtered_g : 0.0F),
                s.stable ? "true" : "false", s.env_ok ? "true" : "false", d(s.temp_c), d(s.humidity_pct),
                d(s.pressure_hpa), wifi_link_ ? "true" : "false", printer_link_ ? "true" : "false",
                platform::TimeService::synced() ? "true" : "false",
                static_cast<unsigned long>(d_.notifier->sentCount()),
                static_cast<unsigned long>(d_.notifier->failedCount()));
  succeed(res, "%s", "");
  std::size_t n = formatStatusText(result_.msg, sizeof(result_.msg));
  const domain::PrinterTelemetry& t = monitor_.telemetry();
  std::snprintf(result_.msg + n, sizeof(result_.msg) - n, "\n📶 Wi-Fi: %s (%d dBm) · 🖨️ Принтер: %s%s%s",
                wifi_link_ ? "так" : "ні", d_.wifi->rssi(), printer_link_ ? "на зв'язку" : "не на зв'язку",
                t.valid ? ", " : "", t.valid ? t.gcode_state.data() : "");
}

void AppCore::cmdBluettiStatus(bool forget) {
  if (d_.bluetti == nullptr) return fail("internal", "no station client");
  if (forget) d_.bluetti->forgetStation();
  const BluettiClient::Status s = d_.bluetti->status();
  char err[sizeof(s.last_error) * 2];
  protocol::jsonEscape(s.last_error, err, sizeof(err));
  char res[256];
  std::snprintf(res, sizeof(res),
                "{\"enabled\":%s,\"found\":%s,\"name\":\"%s\",\"polls\":%lu,\"failures\":%lu,"
                "\"last_error\":\"%s\",\"poll_ms\":%lu,\"fresh\":%s}",
                config_.bluetti.enabled ? "true" : "false", s.found ? "true" : "false", s.name,
                static_cast<unsigned long>(s.polls), static_cast<unsigned long>(s.failures), err,
                static_cast<unsigned long>(s.last_duration_ms), powerFresh(nowMs()) ? "true" : "false");
  succeed(res, "station %s, %lu polls, %lu failures", s.found ? s.name : "not found",
          static_cast<unsigned long>(s.polls), static_cast<unsigned long>(s.failures));
}

void AppCore::cmdManualReport() {
  d_.sensors->pulseLed();
  formatStatusText(text_, sizeof(text_));
  ESP_LOGI(kTag, "manual report:\n%s", text_);
  const bool queued = d_.notifier->send(text_);
  succeed(queued ? "{\"queued\":true}" : "{\"queued\":false}", "%s",
          queued ? "report queued" : "Telegram disabled or queue full");
}

void AppCore::cmdNewSpool(const Command& cmd, QueueHandle_t q, uint32_t now_ms) {
  if (cmd.spool_id == 0) return fail("invalid_args", "spool_id must be non-zero");
  if (!cmd.has_nominal || cmd.nominal_g < 50.0F || cmd.nominal_g > 10000.0F) {
    return fail("invalid_args", "nominal must be 50..10000 g");
  }
  if (cmd.has_core && (cmd.core_g <= 0.0F || cmd.core_g > 2000.0F)) {
    return fail("invalid_args", "core must be 1..2000 g");
  }
  const SensorSnapshot s = d_.sensors->snapshot();
  if (!s.calibrated) return fail("not_calibrated", "scale is not calibrated");

  pending_cmd_ = cmd;
  pending_reply_ = q;
  if (s.stable) {
    // The stability window is the last 3 s, so this reading is fresh.
    finishNewSpool(s.stable_g);
    return;
  }
  pending_new_spool_ = true;
  pending_deadline_ms_ = now_ms + kNewSpoolTimeoutMs;
  ESP_LOGI(kTag, "new_spool: waiting for a stable reading");
}

void AppCore::finishNewSpool(float gross_g) {
  pending_new_spool_ = false;
  const Command& cmd = pending_cmd_;
  domain::SpoolInfo info;
  info.id = cmd.spool_id;
  if (!domain::assignStr(info.name, cmd.text)) domain::assignStr(info.name, "Spool");
  info.nominal_net_g = cmd.nominal_g;
  if (cmd.has_core) info.core_g = cmd.core_g;

  const domain::Registration r = ledger_.registerNew(info, gross_g, platform::TimeService::nowEpoch());
  weight_alerts_.reset();
  cancelTracking();
  persistSpool();
  persistAlerts();

  char res[sizeof(result_.res)];
  std::snprintf(res, sizeof(res),
                "{\"gross\":%.1f,\"baseline_ts\":%lu,\"implied_core\":%.1f,\"plausible\":%s,\"net_start\":%.1f}",
                d(r.gross_g), static_cast<unsigned long>(ledger_.spool().baseline_ts), d(r.implied_core_g),
                r.plausible ? "true" : "false", d(r.net_start_g));
  succeed(res, "spool \"%s\" registered: gross %.1f g, implied core %.0f g%s", info.name.data(), d(r.gross_g),
          d(r.implied_core_g), r.plausible ? "" : " - check nominal, platform and calibration!");
  ESP_LOGI(kTag, "%s", result_.msg);
  reply(pending_reply_);
  pending_reply_ = nullptr;
}

void AppCore::tickPending(uint32_t now_ms) {
  if (pending_new_spool_ && static_cast<int32_t>(now_ms - pending_deadline_ms_) >= 0) {
    pending_new_spool_ = false;
    fail("not_stable", "weight not stable for %lu s", static_cast<unsigned long>(kNewSpoolTimeoutMs / 1000));
    reply(pending_reply_);
    pending_reply_ = nullptr;
  }
}

void AppCore::cmdActivateSpool(const Command& cmd) {
  if (cmd.spool_id == 0 || !cmd.has_nominal || cmd.baseline_g <= 0.0F) {
    return fail("invalid_args", "spool_id, nominal and baseline are required");
  }
  domain::ActiveSpool spool;
  spool.info.id = cmd.spool_id;
  if (!domain::assignStr(spool.info.name, cmd.text)) domain::assignStr(spool.info.name, "Spool");
  spool.info.nominal_net_g = cmd.nominal_g;
  if (cmd.has_core && cmd.core_g > 0.0F) spool.info.core_g = cmd.core_g;
  spool.baseline_gross_g = cmd.baseline_g;
  spool.baseline_ts = cmd.baseline_ts;

  const SensorSnapshot s = d_.sensors->snapshot();
  ledger_.activate(spool, s.stable ? std::optional<float>(s.stable_g) : std::nullopt);
  weight_alerts_.reset();
  cancelTracking();
  persistSpool();
  persistAlerts();
  char res[96];
  std::snprintf(res, sizeof(res), "{\"remaining\":%.1f,\"plausible\":%s}", d(ledger_.remainingGrams().value_or(0.0F)),
                ledger_.plausible() ? "true" : "false");
  succeed(res, "spool \"%s\" active", spool.info.name.data());
}

void AppCore::cmdUpdateSpool(const Command& cmd) {
  if (!ledger_.hasSpool()) return fail("no_spool", "no active spool");
  const uint32_t id = cmd.spool_id != 0 ? cmd.spool_id : ledger_.spool().info.id;
  const bool ok = ledger_.update(id, cmd.text[0] != '\0' ? cmd.text : nullptr,
                                 cmd.has_nominal ? std::optional<float>(cmd.nominal_g) : std::nullopt,
                                 cmd.has_core ? std::optional<float>(cmd.core_g) : std::nullopt);
  if (!ok) return fail("spool_mismatch", "spool id differs from the active one or name too long");
  persistSpool();
  char res[96];
  std::snprintf(res, sizeof(res), "{\"net_start\":%.1f,\"remaining\":%.1f}",
                d(domain::netStartGrams({ledger_.spool().info.nominal_net_g, ledger_.spool().info.core_g,
                                         ledger_.spool().baseline_gross_g})),
                d(ledger_.remainingGrams().value_or(0.0F)));
  succeed(res, "spool updated");
}

void AppCore::cmdArchiveSpool(const Command& cmd) {
  if (!ledger_.hasSpool()) return fail("no_spool", "no active spool");
  const uint32_t id = cmd.spool_id != 0 ? cmd.spool_id : ledger_.spool().info.id;
  if (!ledger_.archive(id)) return fail("spool_mismatch", "spool id differs from the active one");
  weight_alerts_.reset();
  cancelTracking();
  d_.store->clearSpool();
  succeed("{}", "spool archived");
}

void AppCore::cmdSetConfigKey(const Command& cmd) {
  scratch_config_ = config_;
  if (const char* why = domain::setConfigValue(scratch_config_, cmd.text, cmd.value); why != nullptr) {
    return fail("invalid_args", "%s: %s", cmd.text, why);
  }
  char what[sizeof(cmd.text) + sizeof(cmd.value) + 4];
  std::snprintf(what, sizeof(what), "%s = %s", cmd.text, domain::isSecretKey(cmd.text) ? "***" : cmd.value);
  commitConfig(what);
}

void AppCore::cmdSetConfig(const char* patch) {
  scratch_config_ = config_;
  char err[128];
  if (config_json::applyPatch(scratch_config_, patch, err, sizeof(err)) != nullptr) {
    return fail("invalid_args", "%s", err);
  }
  commitConfig("config updated");
}

void AppCore::commitConfig(const char* what) {
  if (const char* why = domain::validate(scratch_config_); why != nullptr) {
    return fail("invalid_args", "%s", why);
  }
  const uint32_t mask = domain::changedSubsystems(config_, scratch_config_);
  if (mask == 0) return succeed("{\"restart\":[]}", "%s (unchanged)", what);
  if (d_.store->saveConfig(scratch_config_) != ESP_OK) return fail("internal", "config save failed");
  config_ = scratch_config_;
  applyConfig(mask);

  static const struct {
    uint32_t bit;
    const char* name;
    bool restarts;
  } kNames[] = {{domain::kSubWifi, "wifi", true},       {domain::kSubTime, "tz", false},
                {domain::kSubTelegram, "telegram", true}, {domain::kSubBambu, "bambu", true},
                {domain::kSubCloud, "cloud", true},       {domain::kSubBle, "ble", true},
                {domain::kSubAlerts, "alerts", false},    {domain::kSubScale, "scale", false},
                {domain::kSubPrinter, "printer", false},  {domain::kSubBluetti, "bluetti", true},
                {domain::kSubPower, "power", false}};
  char restart[96] = {};
  char keys[128] = {};
  std::size_t rn = 0;
  std::size_t kn = 0;
  for (const auto& e : kNames) {
    if ((mask & e.bit) == 0) continue;
    kn += std::snprintf(keys + kn, sizeof(keys) - kn, "%s\"%s\"", kn > 0 ? "," : "", e.name);
    if (e.restarts) rn += std::snprintf(restart + rn, sizeof(restart) - rn, "%s\"%s\"", rn > 0 ? "," : "", e.name);
  }
  char res[160];
  std::snprintf(res, sizeof(res), "{\"restart\":[%s]}", restart);
  succeed(res, "%s", what);
  emit("{\"evt\":\"config_changed\",\"keys\":[%s]}", keys);
}

void AppCore::cmdGetConfig() {
  result_ = CommandResult{};
  if (config_json::encode(config_, result_.res, sizeof(result_.res)) == 0) {
    return fail("internal", "config does not fit");
  }
  result_.ok = true;
  // Console view; long configs are cut, the full JSON is in res.
  std::snprintf(result_.msg, sizeof(result_.msg), "%.600s", result_.res);
}

void AppCore::cmdCalibGet() {
  domain::Calibration cal;
  const bool ok = d_.store->loadCalibration(cal) == ESP_OK;
  char res[128];
  std::snprintf(res, sizeof(res), "{\"offset\":%ld,\"upg\":%.6f,\"calibrated\":%s}", static_cast<long>(cal.offset_raw),
                d(cal.units_per_gram), ok ? "true" : "false");
  if (zero_pending_) {
    succeed(res, "calibration: %s; pending zero offset=%ld (run calib known <g>)", ok ? "stored" : "none",
            static_cast<long>(pending_offset_));
  } else {
    succeed(res, "calibration: %s offset=%ld units_per_gram=%.6f", ok ? "stored" : "none",
            static_cast<long>(cal.offset_raw), d(cal.units_per_gram));
  }
}

void AppCore::cmdCalibZero() {
  const SensorSnapshot s = d_.sensors->snapshot();
  if (!s.hx711_ok || s.raw_count < SensorService::kRawWindow) return fail("not_stable", "not enough HX711 samples yet");
  domain::Calibration cal;
  const bool have_cal = d_.store->loadCalibration(cal) == ESP_OK;
  const bool still = have_cal ? static_cast<float>(s.raw_spread) / std::fabs(cal.units_per_gram) <= kMaxZeroSpreadG
                              : s.raw_spread <= kMaxSpreadUncalibrated;
  if (!still) return fail("not_stable", "platform not still (spread=%ld raw)", static_cast<long>(s.raw_spread));

  char res[48];
  std::snprintf(res, sizeof(res), "{\"offset\":%ld}", static_cast<long>(s.raw_mean));
  if (have_cal) {
    cal.offset_raw = s.raw_mean;
    if (d_.store->saveCalibration(cal) != ESP_OK) return fail("internal", "save failed");
    d_.sensors->setCalibration(cal);
    zero_pending_ = false;
    return succeed(res, "zero saved, offset=%ld (coefficient kept)", static_cast<long>(cal.offset_raw));
  }
  zero_pending_ = true;
  pending_offset_ = s.raw_mean;
  succeed(res, "zero offset=%ld, now put a known weight and run calib known <g>", static_cast<long>(pending_offset_));
}

void AppCore::cmdCalibKnown(float grams) {
  if (!(grams > 0.0F)) return fail("invalid_args", "grams must be > 0");
  domain::Calibration cal;
  const bool have_cal = d_.store->loadCalibration(cal) == ESP_OK;
  if (!zero_pending_ && !have_cal) return fail("not_calibrated", "run calib zero first");
  const int32_t offset = zero_pending_ ? pending_offset_ : cal.offset_raw;

  const SensorSnapshot s = d_.sensors->snapshot();
  if (!s.hx711_ok || s.raw_count < SensorService::kRawWindow || s.raw_spread > kMaxSpreadUncalibrated) {
    return fail("not_stable", "reading not stable (spread=%ld raw)", static_cast<long>(s.raw_spread));
  }
  const auto upg = domain::computeUnitsPerGram(s.raw_mean, offset, grams);
  if (!upg.has_value()) return fail("invalid_args", "no difference from zero - is the weight on the platform?");
  const domain::Calibration updated{offset, *upg};
  if (d_.store->saveCalibration(updated) != ESP_OK) return fail("internal", "save failed");
  d_.sensors->setCalibration(updated);
  zero_pending_ = false;
  char res[80];
  std::snprintf(res, sizeof(res), "{\"upg\":%.6f,\"check_g\":%.1f}", d(*upg), d(updated.toGrams(s.raw_mean)));
  succeed(res, "saved offset=%ld units_per_gram=%.6f check=%.1f g", static_cast<long>(offset), d(*upg),
          d(updated.toGrams(s.raw_mean)));
}

void AppCore::cmdFactoryReset(const char* scope) {
  const bool all = std::strcmp(scope, "all") == 0;
  const bool cfg = all || std::strcmp(scope, "config") == 0;
  const bool spool = all || std::strcmp(scope, "spool") == 0;
  const bool calib = all || std::strcmp(scope, "calib") == 0;
  const bool history = all || std::strcmp(scope, "history") == 0;
  if (!cfg && !spool && !calib && !history) return fail("invalid_args", "scope: config|spool|calib|history|all");

  if (spool && ledger_.hasSpool()) {
    ledger_.archive(ledger_.spool().info.id);
    weight_alerts_.reset();
    cancelTracking();
    d_.store->clearSpool();
  }
  if (calib) {
    d_.store->eraseCalibration();
    d_.sensors->setCalibration(domain::Calibration{});
    zero_pending_ = false;
  }
  if (cfg) {
    scratch_config_ = domain::defaultConfig();
    const uint32_t mask = domain::changedSubsystems(config_, scratch_config_);
    if (d_.store->saveConfig(scratch_config_) != ESP_OK) return fail("internal", "config save failed");
    config_ = scratch_config_;
    applyConfig(mask);
  }
  if (history && d_.history != nullptr) d_.history->clear();
  succeed("{}", "factory reset: %s", scope);
}

void AppCore::applyConfig(uint32_t mask) {
  if (mask & domain::kSubWifi) d_.wifi->apply(config_.wifi);
  if (mask & domain::kSubTime) d_.time->setTimezone(config_.tz.data());
  if (mask & domain::kSubTelegram) d_.notifier->configure(config_.telegram);
  if (mask & domain::kSubBambu) d_.bambu->apply(config_.bambu);
  if (mask & (domain::kSubBluetti | domain::kSubPower)) applyPowerConfig();
  if (mask & domain::kSubAlerts) {
    weight_alerts_.configure(weightAlertConfig(config_));
    humidity_alerts_.configure(humidityAlertConfig(config_));
  }
  if (mask & domain::kSubScale) {
    ledger_.configure(ledgerConfig(config_));
    history_period_s_ = config_.scale.history_period_s;
    ESP_LOGI(kTag, "scale.stable_range_g applies to the weight filter after reboot");
  }
}

// ---------------------------------------------------------------------------- printer

std::size_t AppCore::formatPrinterJson(char* buf, std::size_t cap) const {
  const domain::PrinterTelemetry& t = monitor_.telemetry();
  int n = std::snprintf(buf, cap, "{\"gs\":\"%s\",\"f\":\"%s\"", t.gcode_state.data(), t.file_name.data());
  auto add = [&](const char* fmt, auto... args) {
    if (n >= 0 && static_cast<std::size_t>(n) < cap) n += std::snprintf(buf + n, cap - n, fmt, args...);
  };
  if (t.has_nozzle) add(",\"nt\":\"%.1f\",\"ntt\":%d", d(t.nozzle_temp), static_cast<int>(t.nozzle_target));
  if (t.has_bed) add(",\"bt\":\"%.1f\",\"btt\":%d", d(t.bed_temp), static_cast<int>(t.bed_target));
  add(",\"pct\":%ld,\"rem\":%ld,\"ly\":%ld,\"tly\":%ld", static_cast<long>(t.mc_percent),
      static_cast<long>(t.mc_remaining_min), static_cast<long>(t.layer_num), static_cast<long>(t.total_layers));
  if (t.print_error != 0) add(",\"err\":%ld", static_cast<long>(t.print_error));
  if (t.hw_switch_state >= 0) add(",\"fil\":%s", t.hw_switch_state != 0 ? "true" : "false");
  add("}");
  return n > 0 ? static_cast<std::size_t>(n) : 0;
}

void AppCore::cmdGetPrinterStatus() {
  if (!monitor_.telemetry().valid) {
    char pushall[128];
    if (bambu::buildPushall(pushall, sizeof(pushall)) > 0) d_.bambu->publish(pushall);
    return fail(printer_link_ ? "internal" : "printer_offline", "no telemetry yet, pushall requested");
  }
  char res[sizeof(result_.res)];
  formatPrinterJson(res, sizeof(res));
  succeed(res, "%s", res);
}

bool AppCore::publishGcode(const char* gcode) {
  char json[160];
  return bambu::buildGcodeLine(json, sizeof(json), gcode) > 0 && d_.bambu->publish(json);
}

bool AppCore::printerReady() {
  if (printer_state_ != PrinterCmdState::kIdle) {
    fail("busy", "another printer operation is running");
    return false;
  }
  if (!printer_link_) {
    fail("printer_offline", "no MQTT connection to the printer");
    return false;
  }
  return true;
}

bool AppCore::startHeating(int target_c, uint32_t now_ms) {
  domain::HeatPlanConfig hc;
  hc.start_c = kHeatStartC;
  hc.step_c = config_.printer.bed_step_c;
  const domain::PrinterTelemetry& t = monitor_.telemetry();
  heat_plan_ = domain::buildHeatPlan(target_c, t.has_bed ? std::optional<float>(t.bed_temp) : std::nullopt, hc);
  if (heat_plan_.count == 0) return false;
  heat_index_ = 0;
  last_heat_step_ms_ = now_ms - static_cast<uint32_t>(config_.printer.bed_step_s) * 1000;  // first step now
  printer_state_ = PrinterCmdState::kHeating;
  ESP_LOGI(kTag, "heat_bed target=%d steps=%u", target_c, static_cast<unsigned>(heat_plan_.count));
  return true;
}

void AppCore::cmdHeatBed(int target_c, uint32_t now_ms) {
  if (target_c <= 0) target_c = 61;
  if (target_c > 110) return fail("invalid_args", "target must be 0..110");
  if (!printerReady()) return;
  if (!startHeating(target_c, now_ms)) return fail("invalid_args", "no heating steps");
  char res[32];
  std::snprintf(res, sizeof(res), "{\"steps\":%u}", static_cast<unsigned>(heat_plan_.count));
  succeed(res, "bed heating to %d C in %u steps", target_c, static_cast<unsigned>(heat_plan_.count));
}

void AppCore::cmdHeatNozzle(int target_c) {
  if (target_c <= 0) target_c = config_.printer.load_temp_c;
  if (target_c > 300) return fail("invalid_args", "target must be 0..300");
  if (!printerReady()) return;
  // Single non-waiting M104: unlike the glass bed, the nozzle has no thermal-shock risk.
  char gcode[24];
  std::snprintf(gcode, sizeof(gcode), "M104 S%d\n", target_c);
  if (!publishGcode(gcode)) return fail("printer_offline", "publish failed");
  succeed("{}", "nozzle target %d C", target_c);
}

void AppCore::cmdReprint(const char* file, int bed_c, uint32_t now_ms) {
  if (bed_c < 0 || bed_c > 110) return fail("invalid_args", "bed must be 0..110");
  if (bed_c == 0) bed_c = config_.printer.reprint_bed_c;
  if (!printerReady()) return;
  if (monitor_.isRunning()) return fail("printing", "printer is printing");
  const bool has_override = file != nullptr && file[0] != '\0';
  if (!has_override && monitor_.lastGcodeFile()[0] == '\0') return fail("no_file", "no previous file to reprint");
  std::snprintf(reprint_file_, sizeof(reprint_file_), "%s", has_override ? file : "");
  if (!startHeating(bed_c, now_ms)) return fail("internal", "no heating steps");
  reprint_after_heat_ = true;
  char res[24];
  std::snprintf(res, sizeof(res), "{\"bed\":%d}", bed_c);
  succeed(res, "reprint of %s after heating the bed to %d C", has_override ? file : monitor_.lastGcodeFile(), bed_c);
}

void AppCore::sendReprint() {
  const char* file = reprint_file_[0] != '\0' ? reprint_file_ : monitor_.lastGcodeFile();
  char json[512];
  if (bambu::buildProjectFile(json, sizeof(json), file, monitor_.lastProjectParam(), files_.findUrl(file)) == 0) {
    ESP_LOGW(kTag, "reprint: cannot build command for %s", file);
    return;
  }
  ESP_LOGI(kTag, "reprint: %s", json);
  d_.bambu->publish(json);
  reprint_file_[0] = '\0';
}

void AppCore::cmdLoadFilament(int target_c) {
  if (!printerReady()) return;
  if (monitor_.isRunning()) return fail("printing", "printer is printing");
  if (target_c <= 0) target_c = config_.printer.load_temp_c;
  const domain::PrinterTelemetry& t = monitor_.telemetry();
  char json[256];
  if (bambu::buildLoadFilament(json, sizeof(json), t.has_nozzle ? static_cast<int>(t.nozzle_temp) : 0, target_c) == 0 ||
      !d_.bambu->publish(json)) {
    return fail("printer_offline", "publish failed");
  }
  succeed("{}", "load filament at %d C", target_c);
}

void AppCore::cmdUnloadFilament() {
  if (!printerReady()) return;
  if (monitor_.isRunning()) return fail("printing", "printer is printing");
  char json[256];
  if (bambu::buildUnloadFilament(json, sizeof(json)) == 0 || !d_.bambu->publish(json)) {
    return fail("printer_offline", "publish failed");
  }
  succeed("{}", "unload filament");
}

void AppCore::cmdListFiles() {
  char names[kBleFilesLimit + 16];
  if (bambu::encodeFileNames(files_, names, sizeof(names), kBleFilesLimit) == 0) std::snprintf(names, sizeof(names), "[]");
  char res[sizeof(result_.res)];
  std::snprintf(res, sizeof(res), "{\"files\":%s}", names);
  succeed(res, "%s", names);
}

void AppCore::tickPrinter(uint32_t now_ms) {
  if (printer_state_ == PrinterCmdState::kWaitingReprint) {
    if ((now_ms - reprint_wait_start_ms_) >= kReprintPostHeatDelayMs) {
      printer_state_ = PrinterCmdState::kIdle;
      sendReprint();
    }
    return;
  }
  if (printer_state_ != PrinterCmdState::kHeating) return;
  if ((now_ms - last_heat_step_ms_) < static_cast<uint32_t>(config_.printer.bed_step_s) * 1000) return;

  if (heat_index_ < heat_plan_.count) {
    char gcode[24];
    std::snprintf(gcode, sizeof(gcode), "M190 S%d\n", heat_plan_.steps[heat_index_]);
    publishGcode(gcode);
    ESP_LOGI(kTag, "heat step %u/%u -> M190 S%d", static_cast<unsigned>(heat_index_ + 1),
             static_cast<unsigned>(heat_plan_.count), heat_plan_.steps[heat_index_]);
    ++heat_index_;
    last_heat_step_ms_ = now_ms;
    return;
  }
  printer_state_ = PrinterCmdState::kIdle;
  ESP_LOGI(kTag, "heating sequence complete");
  if (reprint_after_heat_) {
    reprint_after_heat_ = false;
    printer_state_ = PrinterCmdState::kWaitingReprint;
    reprint_wait_start_ms_ = now_ms;
  }
}

// ---------------------------------------------------------------------------- history

void AppCore::recordHistory(uint32_t now_ms) {
  if (d_.history == nullptr || !d_.history->ready()) return;
  const uint32_t period_ms = static_cast<uint32_t>(history_period_s_.load()) * 1000;
  if (history_recorded_once_ && (now_ms - last_history_ms_) < period_ms) return;
  const uint32_t ts = platform::TimeService::nowEpoch();
  if (ts == 0) return;  // contract v2 §7: no records without synchronised time

  namespace hf = protocol::history_flags;
  const SensorSnapshot s = d_.sensors->snapshot();
  protocol::HistoryRecord r;
  r.ts = ts;
  r.spool_id = ledger_.hasSpool() ? ledger_.spool().info.id : 0;
  r.gross_g = !s.weight_valid ? NAN : s.stable ? s.stable_g : s.filtered_g;
  if (const auto rem = ledger_.remainingGrams(); ledger_.weightKnown() && rem.has_value() && std::isfinite(*rem)) {
    r.remaining_g = static_cast<int16_t>(std::lround(std::fmax(-32767.0F, std::fmin(32767.0F, *rem))));
  }
  if (s.env_ok) {
    r.temp_c_x100 = static_cast<int16_t>(std::lround(s.temp_c * 100.0F));
    r.humidity_x100 = static_cast<uint16_t>(std::lround(s.humidity_pct * 100.0F));
    r.pressure_hpa_x10 = static_cast<uint16_t>(std::lround(s.pressure_hpa * 10.0F));
    r.flags |= hf::kEnvValid;
  }
  if (s.stable) r.flags |= hf::kWeightStable;
  if (monitor_.printActive()) r.flags |= hf::kDuringPrint;
  if (monitor_.isRunning()) r.flags |= hf::kPrinterRunning;

  history_recorded_once_ = true;
  last_history_ms_ = now_ms;
  if (d_.history->append(r) != ESP_OK) ESP_LOGW(kTag, "history append failed");
  recordPower(now_ms);
}

// ---------------------------------------------------------------------------- BLE outputs

void AppCore::emit(const char* fmt, ...) {
  if (sinks_.on_event == nullptr) return;
  char json[384];
  va_list args;
  va_start(args, fmt);
  const int n = std::vsnprintf(json, sizeof(json), fmt, args);
  va_end(args);
  if (n > 0 && static_cast<std::size_t>(n) < sizeof(json)) sinks_.on_event(json, sinks_.ctx);
}

protocol::StatePacket AppCore::buildState() const {
  namespace f = protocol::state_flags;
  const SensorSnapshot s = d_.sensors->snapshot();
  const domain::PrinterTelemetry& t = monitor_.telemetry();
  protocol::StatePacket p;
  p.spool_state = static_cast<protocol::SpoolState>(ledger_.state());  // same numbering

  uint16_t flags = 0;
  if (s.weight_valid) flags |= f::kWeightValid;
  if (s.stable) flags |= f::kWeightStable;
  if (monitor_.printActive()) flags |= f::kDuringPrint;
  if (s.env_ok) flags |= f::kEnvValid;
  if (wifi_link_) flags |= f::kWifiUp;
  if (printer_link_) flags |= f::kPrinterLink;
  if (platform::TimeService::synced()) flags |= f::kTimeSynced;
  if (s.calibrated) flags |= f::kCalibrated;
  if (t.valid && t.hw_switch_state >= 0) flags |= f::kFilamentKnown;
  if (t.valid && t.hw_switch_state > 0) flags |= f::kFilamentPresent;
  if (!domain::isComplete(config_)) flags |= f::kConfigIncomplete;
  if (ledger_.plausible()) flags |= f::kSpoolPlausible;
  if (powerFresh(nowMs())) {
    flags |= f::kPowerLink;
    if (power_.onBattery()) flags |= f::kPowerOnBattery;
  }
  p.flags = flags;

  // Unstable readings are rounded to 1 g so that ADC noise does not flood notifications.
  p.gross_g = !s.weight_valid ? NAN : s.stable ? s.stable_g : std::round(s.filtered_g);
  p.remaining_g = ledger_.remainingGrams().value_or(NAN);
  p.consumed_g = ledger_.consumedGrams().value_or(NAN);
  p.remaining_tol_g = static_cast<uint16_t>(std::lround(ledger_.remainingToleranceGrams()));
  if (ledger_.hasSpool()) {
    p.spool_id = ledger_.spool().info.id;
    p.baseline_ts = ledger_.spool().baseline_ts;
  }
  if (s.env_ok) {
    p.temp_c_x100 = static_cast<int16_t>(std::lround(s.temp_c * 100.0F));
    p.humidity_x100 = static_cast<uint16_t>(std::lround(s.humidity_pct * 100.0F));
    p.pressure_hpa_x10 = static_cast<uint16_t>(std::lround(s.pressure_hpa * 10.0F));
  }

  using PS = protocol::PrinterState;
  PS ps = PS::kUnknown;
  if (!printer_link_) {
    ps = d_.bambu->connected() || config_.bambu.enabled ? PS::kOffline : PS::kUnknown;
  } else if (t.valid) {
    const char* g = t.gcode_state.data();
    ps = std::strcmp(g, "IDLE") == 0      ? PS::kIdle
         : std::strcmp(g, "PREPARE") == 0 ? PS::kPrepare
         : std::strcmp(g, "RUNNING") == 0 ? PS::kRunning
         : (std::strcmp(g, "PAUSE") == 0 || std::strcmp(g, "PAUSED") == 0) ? PS::kPause
         : (std::strcmp(g, "FINISH") == 0 || std::strcmp(g, "FINISHED") == 0) ? PS::kFinish
         : std::strcmp(g, "FAILED") == 0 ? PS::kFailed
                                          : PS::kUnknown;
  }
  p.printer_state = ps;
  p.printer_cmd_state = static_cast<protocol::PrinterCmdState>(printer_state_);  // same numbering
  p.device_ts = platform::TimeService::nowEpoch();
  p.uptime_s = static_cast<uint32_t>(esp_timer_get_time() / 1000000);
  return p;
}

void AppCore::publishState(uint32_t now_ms, bool force) {
  const protocol::StateBytes bytes = protocol::encodeState(buildState());
  const bool changed = !state_sent_once_ || std::memcmp(bytes.data(), state_bytes_.data(), kStateCompareBytes) != 0;
  const uint32_t since = now_ms - last_state_ms_;

  portENTER_CRITICAL(&snapshot_mux_);
  state_bytes_ = bytes;  // reads always see the freshest value
  portEXIT_CRITICAL(&snapshot_mux_);

  if (!force && !(changed && since >= kStateMinIntervalMs) && since < kStateHeartbeatMs) return;
  state_sent_once_ = true;
  last_state_ms_ = now_ms;
  if (sinks_.on_state != nullptr) sinks_.on_state(bytes, sinks_.ctx);
}

void AppCore::publishPrinter(uint32_t now_ms) {
  if (!printer_dirty_ || !monitor_.telemetry().valid || (now_ms - last_printer_ms_) < kPrinterMinIntervalMs) return;
  printer_dirty_ = false;
  last_printer_ms_ = now_ms;
  char json[sizeof(printer_json_)];
  formatPrinterJson(json, sizeof(json));
  portENTER_CRITICAL(&snapshot_mux_);
  std::memcpy(printer_json_, json, sizeof(json));
  portEXIT_CRITICAL(&snapshot_mux_);
  if (sinks_.on_printer != nullptr) sinks_.on_printer(json, sinks_.ctx);
}

// A reading counts as current for three polls (or 10 min), after that the link is "lost".
bool AppCore::powerFresh(uint32_t now_ms) const {
  if (!config_.bluetti.enabled || !power_.hasReading()) return false;
  const uint32_t window = std::max<uint32_t>(600000U, static_cast<uint32_t>(config_.bluetti.poll_s) * 3000U);
  return now_ms - power_.lastReadingMs() < window;
}

protocol::PowerPacket AppCore::buildPowerPacket(uint32_t now_ms) const {
  namespace pf = protocol::power_flags;
  protocol::PowerPacket p;
  if (power_.hasReading()) {
    const domain::PowerReading& r = power_.last();
    p.soc = r.soc;
    p.ac_in_w = r.ac_in_w;
    p.dc_in_w = r.dc_in_w;
    p.ac_out_w = r.ac_out_w;
    p.dc_out_w = r.dc_out_w;
    p.grid_v_x10 = r.grid_v_x10;
    p.runtime_min = static_cast<uint16_t>(std::min<uint32_t>(power_.runtimeMinutes(), 65535U));
    if (r.gridPresent()) p.flags |= pf::kGrid;
    if (r.charging()) p.flags |= pf::kCharging;
    if (r.ac_on) p.flags |= pf::kAcOn;
    if (r.dc_on) p.flags |= pf::kDcOn;
    if (power_.onBattery()) p.flags |= pf::kOnBattery;
    p.age_min = static_cast<uint8_t>(std::min<uint32_t>((now_ms - power_.lastReadingMs()) / 60000U, 255U));
  }
  if (powerFresh(now_ms)) p.flags |= pf::kFresh;
  if (config_.bluetti.enabled) p.flags |= pf::kEnabled;
  return p;
}

void AppCore::publishPower(uint32_t now_ms) {
  constexpr uint32_t kPowerHeartbeatMs = 60000;
  if (!power_dirty_ && now_ms - last_power_ms_ < kPowerHeartbeatMs) return;
  power_dirty_ = false;
  last_power_ms_ = now_ms;
  const protocol::PowerBytes bytes = protocol::encodePower(buildPowerPacket(now_ms));
  portENTER_CRITICAL(&snapshot_mux_);
  power_bytes_ = bytes;
  portEXIT_CRITICAL(&snapshot_mux_);
  if (sinks_.on_power != nullptr && config_.bluetti.enabled) sinks_.on_power(bytes, sinks_.ctx);
}

// Power history shares the HISTORY journal (record flag kPowerRecord): one per history period
// while the station data is fresh, plus one at each outage start/end for exact bands.
void AppCore::recordPower(uint32_t now_ms) {
  if (d_.history == nullptr || !d_.history->ready() || !powerFresh(now_ms)) return;
  const uint32_t ts = platform::TimeService::nowEpoch();
  if (ts == 0 || ts == last_power_record_ts_) return;  // ts unique per kind: the sync cursor relies on it
  last_power_record_ts_ = ts;
  if (d_.history->append(protocol::powerToHistory(buildPowerPacket(now_ms), ts)) != ESP_OK) {
    ESP_LOGW(kTag, "power history append failed");
  }
}

protocol::PowerBytes AppCore::latestPower() const {
  portENTER_CRITICAL(&snapshot_mux_);
  const protocol::PowerBytes copy = power_bytes_;
  portEXIT_CRITICAL(&snapshot_mux_);
  return copy;
}

protocol::StateBytes AppCore::latestState() const {
  portENTER_CRITICAL(&snapshot_mux_);
  const protocol::StateBytes copy = state_bytes_;
  portEXIT_CRITICAL(&snapshot_mux_);
  return copy;
}

std::size_t AppCore::latestPrinter(char* buf, std::size_t cap) const {
  if (cap == 0) return 0;
  portENTER_CRITICAL(&snapshot_mux_);
  std::snprintf(buf, cap, "%s", printer_json_[0] != '\0' ? printer_json_ : "{}");
  portEXIT_CRITICAL(&snapshot_mux_);
  return std::strlen(buf);
}

// ---------------------------------------------------------------------------- persistence

void AppCore::persistSpool() {
  if (ledger_.hasSpool() && d_.store->saveSpool(ledger_.spool()) != ESP_OK) ESP_LOGW(kTag, "spool save failed");
}

void AppCore::persistAlerts() {
  static uint8_t saved_mask = 0xFF;
  const uint8_t mask = weight_alerts_.sentMask();
  if (mask == saved_mask) return;  // NVS writes only on change (flash wear)
  if (d_.store->saveAlertMask(mask) == ESP_OK) saved_mask = mask;
}

void AppCore::persistFiles() {
  auto names = std::make_unique<char[]>(kFilesNamesCap);
  auto urls = std::make_unique<char[]>(kFilesUrlsCap);
  if (bambu::encodeFileNames(files_, names.get(), kFilesNamesCap) == 0 ||
      bambu::encodeFileUrls(files_, urls.get(), kFilesUrlsCap) == 0 ||
      d_.store->saveFiles(names.get(), urls.get()) != ESP_OK) {
    ESP_LOGW(kTag, "recent files save failed");
  }
}

void AppCore::loadFiles() {
  auto names = std::make_unique<char[]>(kFilesNamesCap);
  auto urls = std::make_unique<char[]>(kFilesUrlsCap);
  if (d_.store->loadFiles(names.get(), kFilesNamesCap, urls.get(), kFilesUrlsCap) == ESP_OK) {
    bambu::decodeFiles(names.get(), urls.get(), files_);
    ESP_LOGI(kTag, "loaded %u recent files", static_cast<unsigned>(files_.size()));
  }
}

}  // namespace fsense::services
