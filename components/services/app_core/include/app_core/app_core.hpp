#pragma once

// The single owner of domain state (ADR 0004): active spool, alerts, printer monitor,
// recent files, the stepped-heating / reprint state machine and the device config.
// Other tasks only post events or call commands; nothing else touches this state.

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "bambu_client/bambu_client.hpp"
#include "config_store/config_store.hpp"
#include "history_log/history_log.hpp"
#include "domain/alert_policy.hpp"
#include "domain/config_model.hpp"
#include "domain/heat_plan.hpp"
#include "domain/power_policy.hpp"
#include "bluetti_client/bluetti_client.hpp"
#include "domain/print_tracker.hpp"
#include "domain/printer_monitor.hpp"
#include "domain/recent_files.hpp"
#include "domain/spool_ledger.hpp"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "notifier/notifier.hpp"
#include "protocol/power_codec.hpp"
#include "protocol/state_codec.hpp"
#include "sensor_service/sensor_service.hpp"
#include "time_service/time_service.hpp"
#include "wifi_manager/wifi_manager.hpp"

namespace fsense::services {

enum class CommandType : uint8_t {
  kStatus,
  kManualReport,
  kNewSpool,
  kActivateSpool,
  kUpdateSpool,
  kArchiveSpool,
  kSetConfigKey,
  kGetPrinterStatus,
  kHeatBed,
  kHeatNozzle,
  kPrinterCancel,
  kReprint,
  kLoadFilament,
  kUnloadFilament,
  kListFiles,
  kGetState,      // forces a STATE publication
  kGetConfig,
  kSetConfig,     // payload = JSON patch
  kCalibGet,
  kCalibZero,
  kCalibKnown,    // grams
  kFactoryReset,  // text = config|spool|calib|history|all
  kBluettiStatus, // F8; int_arg = 1: forget the station and search again
};

// Flat command (contract v2 §4); unused fields stay default.
struct Command {
  CommandType type = CommandType::kStatus;
  uint32_t spool_id = 0;
  int32_t int_arg = 0;   // temperatures; 0 = default
  int32_t int_arg2 = 0;  // reprint: bed temperature, 0 = printer.reprint_bed_c
  float grams = 0.0F;    // calib_known
  bool has_nominal = false;
  float nominal_g = 0.0F;
  bool has_core = false;
  float core_g = 0.0F;  // <= 0 with has_core clears it (update_spool)
  float baseline_g = 0.0F;
  uint32_t baseline_ts = 0;
  char text[96] = {};    // spool name, file name or config key
  char value[160] = {};  // config value
  const char* payload = nullptr;  // set_config patch; valid while the synchronous call() runs
};

struct CommandResult {
  bool ok = false;
  const char* err = "";  // contract v2 §5.2 error code, static string
  char res[1024] = {};   // JSON object for "res" (get_config is ~600 bytes)
  char msg[640] = {};    // human-readable text (console)
};

class AppCore {
 public:
  struct Deps {
    platform::ConfigStore* store = nullptr;
    SensorService* sensors = nullptr;
    Notifier* notifier = nullptr;
    BluettiClient* bluetti = nullptr;  // optional (F8)
    BambuClient* bambu = nullptr;
    platform::WifiManager* wifi = nullptr;
    platform::TimeService* time = nullptr;
    platform::HistoryLog* history = nullptr;
  };

  // Outputs towards the BLE gateway; called from the app_core task, must not block.
  struct Sinks {
    void (*on_state)(const protocol::StateBytes& state, void* ctx) = nullptr;  // <= 2 Hz, >= every 60 s
    void (*on_printer)(const char* json, void* ctx) = nullptr;                 // <= every 2 s
    void (*on_event)(const char* json, void* ctx) = nullptr;                   // contract v2 §5.3
    void (*on_power)(const protocol::PowerBytes& power, void* ctx) = nullptr;  // F8: new reading, >= every 60 s
    void* ctx = nullptr;
  };

  void setSinks(const Sinks& sinks) { sinks_ = sinks; }  // before start()
  esp_err_t start(const Deps& deps, const domain::DeviceConfig& config);

  // Latest published snapshots, safe from any task.
  protocol::StateBytes latestState() const;
  std::size_t latestPrinter(char* buf, std::size_t cap) const;
  protocol::PowerBytes latestPower() const;
  uint16_t historyPeriodSeconds() const { return history_period_s_.load(); }

  // Synchronous call from another task. reply: caller-owned queue, length 1, item size
  // sizeof(CommandResult). Returns false on timeout.
  bool call(const Command& cmd, CommandResult& out, QueueHandle_t reply, uint32_t timeout_ms);

  // C-style callbacks for SensorService / WifiManager / BambuClient (ctx = AppCore*).
  static void onStableWeight(float stable_g, uint32_t now_ms, void* ctx);
  static void onEnv(float temp_c, float humidity_pct, float pressure_hpa, void* ctx);
  static void onButton(std::size_t index, drivers::ButtonEvent event, void* ctx);
  static void onWifiLink(bool up, void* ctx);
  static void onBambuReport(const domain::BambuReport& report, void* ctx);
  static void onBambuLink(bool up, void* ctx);
  static void onPowerReading(const domain::PowerReading& reading, void* ctx);

 private:
  enum class EventType : uint8_t { kWeight, kEnv, kButton, kWifiLink, kBambuLink, kCommand, kPower };

  struct Event {
    EventType type = EventType::kWeight;
    float a = 0.0F, b = 0.0F, c = 0.0F;
    uint32_t t = 0;
    uint8_t index = 0;
    bool flag = false;
    QueueHandle_t reply = nullptr;
    Command cmd{};
    domain::PowerReading power{};
  };

  enum class PrinterCmdState : uint8_t { kIdle, kHeating, kWaitingReprint };

  static void taskEntry(void* arg);
  void run();
  void post(const Event& ev);
  uint32_t nowMs() const;

  void handleEvent(const Event& ev);
  void handleStableWeight(float gross_g, uint32_t now_ms);
  void handleEnv(float temp_c, float humidity_pct, float pressure_hpa, uint32_t now_ms);
  void handleReport(const domain::BambuReport& report, uint32_t now_ms);
  void cancelTracking();
  void persistPrintStart();
  void resumeTracking(const char* file, uint32_t now_ms);
  void handleCommand(const Command& cmd, QueueHandle_t reply, uint32_t now_ms);
  void tickPrinter(uint32_t now_ms);
  void tickPending(uint32_t now_ms);
  void handlePower(const domain::PowerReading& reading, uint32_t now_ms);
  void tickPower(uint32_t now_ms);
  void reportPowerEvent(const domain::PowerEvent& event);
  void recordHistory(uint32_t now_ms);

  // Commands
  void cmdStatus();
  void cmdManualReport();
  void cmdBluettiStatus(bool forget);
  void cmdNewSpool(const Command& cmd, QueueHandle_t reply, uint32_t now_ms);
  void finishNewSpool(float gross_g);
  void cmdActivateSpool(const Command& cmd);
  void cmdUpdateSpool(const Command& cmd);
  void cmdArchiveSpool(const Command& cmd);
  void cmdSetConfigKey(const Command& cmd);
  void cmdGetPrinterStatus();
  void cmdHeatBed(int target_c, uint32_t now_ms);
  void cmdHeatNozzle(int target_c);
  void cmdReprint(const char* file, int bed_c, uint32_t now_ms);
  void cmdLoadFilament(int target_c);
  void cmdUnloadFilament();
  void cmdListFiles();
  void cmdGetConfig();
  void cmdSetConfig(const char* patch);
  void cmdCalibGet();
  void cmdCalibZero();
  void cmdCalibKnown(float grams);
  void cmdFactoryReset(const char* scope);
  void commitConfig(const char* what);  // scratch_config_ -> config_, save, apply, event

  bool startHeating(int target_c, uint32_t now_ms);
  void sendReprint();
  bool publishGcode(const char* gcode);
  bool printerReady();  // fills result_ with busy/offline/printing errors

  // Helpers
  void applyConfig(uint32_t changed_mask);
  void persistSpool();
  void persistAlerts();
  void persistFiles();
  void loadFiles();
  void notify(const char* header);  // header + blank line + status text
  std::size_t formatStatusText(char* buf, std::size_t cap) const;
  std::size_t formatPrinterJson(char* buf, std::size_t cap) const;
  void fail(const char* code, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
  void succeed(const char* res_json, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
  void reply(QueueHandle_t q);
  void emit(const char* fmt, ...) __attribute__((format(printf, 2, 3)));  // async EVT event
  protocol::StatePacket buildState() const;
  void publishState(uint32_t now_ms, bool force);
  void publishPrinter(uint32_t now_ms);

  Deps d_{};
  domain::DeviceConfig config_{};
  domain::DeviceConfig scratch_config_{};

  domain::SpoolLedger ledger_{};
  domain::WeightAlerts weight_alerts_{};
  domain::HumidityAlerts humidity_alerts_{};
  domain::PrintTracker tracker_{};
  domain::PowerPolicy power_{};
  bool paused_for_power_ = false;  // one automatic pause per outage
  void applyPowerConfig();
  void maybePauseForPower(const domain::PowerReading& r);
  domain::PrinterMonitor monitor_{};
  domain::RecentFiles files_{};
  bool printer_link_ = false;
  bool wifi_link_ = false;
  bool has_idle_weight_ = false;
  float last_idle_gross_g_ = 0.0F;

  // Printer command state machine (port of Application::tickPrinterCmdState)
  PrinterCmdState printer_state_ = PrinterCmdState::kIdle;
  domain::HeatPlan heat_plan_{};
  std::size_t heat_index_ = 0;
  uint32_t last_heat_step_ms_ = 0;
  bool reprint_after_heat_ = false;
  uint32_t reprint_wait_start_ms_ = 0;
  char reprint_file_[96] = {};

  // new_spool waiting for a stable reading
  bool pending_new_spool_ = false;
  Command pending_cmd_{};
  QueueHandle_t pending_reply_ = nullptr;
  uint32_t pending_deadline_ms_ = 0;

  Sinks sinks_{};
  std::atomic<uint16_t> history_period_s_{300};
  bool history_recorded_once_ = false;
  uint32_t last_history_ms_ = 0;
  mutable portMUX_TYPE snapshot_mux_ = portMUX_INITIALIZER_UNLOCKED;
  protocol::StateBytes state_bytes_{};
  char printer_json_[256] = {};
  protocol::PowerBytes power_bytes_{};
  bool power_dirty_ = false;
  uint32_t last_power_ms_ = 0;
  void publishPower(uint32_t now_ms);
  protocol::PowerPacket buildPowerPacket(uint32_t now_ms) const;
  void recordPower(uint32_t now_ms);
  uint32_t last_power_record_ts_ = 0;
  bool powerFresh(uint32_t now_ms) const;
  uint32_t last_state_ms_ = 0;
  bool state_sent_once_ = false;
  bool printer_dirty_ = false;
  uint32_t last_printer_ms_ = 0;
  bool zero_pending_ = false;
  int32_t pending_offset_ = 0;

  CommandResult result_{};
  char text_[Notifier::kMaxText] = {};
  domain::BambuReport report_{};

  static constexpr std::size_t kEventDepth = 10;
  QueueHandle_t events_ = nullptr;
  StaticQueue_t events_buf_{};
  uint8_t events_storage_[kEventDepth * sizeof(Event)]{};

  static constexpr std::size_t kReportDepth = 3;
  QueueHandle_t reports_ = nullptr;
  StaticQueue_t reports_buf_{};
  uint8_t reports_storage_[kReportDepth * sizeof(domain::BambuReport)]{};

  static constexpr uint32_t kStackBytes = 8192;
  StaticTask_t task_buf_{};
  StackType_t stack_[kStackBytes]{};
  TaskHandle_t task_ = nullptr;
};

}  // namespace fsense::services
