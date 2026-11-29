#pragma once

// Debug/bring-up REPL over USB Serial/JTAG (esp_console). Commands:
//   weight | env | calib show|zero|known <g> | cfg show|migration|keys|set <key> <value>
//   status | report | spool show|new|update|archive | printer ... | diag | reboot
// The app (BLE v2) is the primary UI; this console replaces the Arduino CalibrationConsole.

#include "app_core/app_core.hpp"
#include "bluetti_client/bluetti_client.hpp"
#include "config_store/config_store.hpp"
#include "esp_err.h"
#include "sensor_service/sensor_service.hpp"

namespace fsense::services {

class DevConsole {
 public:
  esp_err_t start(platform::ConfigStore& store, SensorService& sensors, AppCore& app);
  void setBluetti(BluettiClient* bluetti) { bluetti_ = bluetti; }

 private:
  static int cmdWeight(void* ctx, int argc, char** argv);
  static int cmdEnv(void* ctx, int argc, char** argv);
  static int cmdCalib(void* ctx, int argc, char** argv);
  static int cmdCfg(void* ctx, int argc, char** argv);
  static int cmdDiag(void* ctx, int argc, char** argv);
  static int cmdReboot(void* ctx, int argc, char** argv);
  static int cmdStatus(void* ctx, int argc, char** argv);
  static int cmdReport(void* ctx, int argc, char** argv);
  static int cmdSpool(void* ctx, int argc, char** argv);
  static int cmdPrinter(void* ctx, int argc, char** argv);
  static int cmdPower(void* ctx, int argc, char** argv);

  int execute(uint32_t timeout_ms = 5000);  // runs cmd_ on app_core, prints result_


  platform::ConfigStore* store_ = nullptr;
  AppCore* app_ = nullptr;
  Command cmd_{};
  CommandResult result_{};
  QueueHandle_t reply_ = nullptr;
  StaticQueue_t reply_buf_{};
  uint8_t reply_storage_[sizeof(CommandResult)]{};
  SensorService* sensors_ = nullptr;
  BluettiClient* bluetti_ = nullptr;
};

}  // namespace fsense::services
