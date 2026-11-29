#pragma once

// NimBLE GATT server implementing BLE contract v2 (docs/shared/02_ble_contract_v2.md):
// STATE / PRINTER / CMD / EVT / HISTORY characteristics, Device Information, LE Secure
// Connections bonding that is accepted only inside the pairing window.
//
// Threads: NimBLE host task (GAP/GATT callbacks, never blocks), "ble_cmd" worker (parses
// CMD writes and calls app_core synchronously), app_core task (pushes STATE/PRINTER/events
// through the sinks below), esp_timer task (advertising mode, pairing window, calib stream).

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "app_core/app_core.hpp"
#include "protocol/power_codec.hpp"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "history_log/history_log.hpp"
#include "protocol/state_codec.hpp"
#include "sensor_service/sensor_service.hpp"
#include "wifi_manager/wifi_manager.hpp"

union ble_store_value;

namespace fsense::services {

class BleGateway {
 public:
  struct Deps {
    AppCore* app = nullptr;
    SensorService* sensors = nullptr;
    platform::WifiManager* wifi = nullptr;
    platform::HistoryLog* history = nullptr;
  };

  esp_err_t start(const Deps& deps, const char* device_name);

  // Long press of button 1: accept new bonds for 2 minutes.
  void openPairingWindow();
  bool pairingWindowOpen() const { return pairing_window_.load(); }

  // AppCore::Sinks (ctx = BleGateway*); app_core task context.
  static void onState(const protocol::StateBytes& state, void* ctx);
  static void onPrinter(const char* json, void* ctx);
  static void onPower(const protocol::PowerBytes& power, void* ctx);
  static void onEvent(const char* json, void* ctx);

  // NimBLE C callbacks; public only so the translation unit's trampolines can reach them.
  int handleGap(void* event);
  int handleAccess(uint16_t conn_handle, uint16_t attr_handle, void* ctxt);
  void handleSync();

 private:
  static constexpr std::size_t kMaxConns = 2;
  static constexpr std::size_t kMaxCmd = 512;

  struct Conn {
    bool used = false;
    uint16_t handle = 0;
    bool encrypted = false;
    bool sub_state = false;
    bool sub_printer = false;
    bool sub_power = false;
    bool sub_evt = false;
    bool sub_history = false;
    uint16_t mtu = 23;
  };

  struct Inbound {
    uint16_t conn_handle;
    uint16_t len;
    char data[kMaxCmd + 1];
  };

  enum class Target : uint8_t { kState, kPrinter, kEvt, kPower };

  static void workerEntry(void* arg);
  void workerRun();
  void handleCommand(uint16_t conn_handle, const char* json, std::size_t len);
  // power: power-station records (kind "power") instead of weight/environment ones.
  void streamHistory(uint16_t conn_handle, uint32_t seq, uint32_t since, uint32_t limit, bool power);
  uint16_t mtuOf(uint16_t conn_handle);
  void respondOk(uint16_t conn_handle, uint32_t seq, const char* res_json);
  void respondErr(uint16_t conn_handle, uint32_t seq, const char* code, const char* msg);

  // Sends one notification; may wait briefly for mbufs unless called from the host task.
  bool notifyRaw(uint16_t conn_handle, uint16_t attr_handle, const void* data, std::size_t len, bool may_wait);
  void sendEvt(const char* json, std::size_t len, int only_conn, bool may_wait);  // only_conn < 0: all
  void broadcast(Target target, const void* data, std::size_t len, bool may_wait);
  void sendStateTo(uint16_t conn_handle, bool may_wait);
  void sendPrinterTo(uint16_t conn_handle, bool may_wait);
  void sendPowerTo(uint16_t conn_handle, bool may_wait);
  void withPairingFlag(protocol::StateBytes& bytes) const;

  void startAdvertising(bool fast);
  void updateLed();
  Conn* findConn(uint16_t handle);
  std::size_t connCount() const;

  static void onFastAdvTimeout(void* arg);
  static void onPairingTimeout(void* arg);
  static int storeWrite(int obj_type, const union ble_store_value* val);
  void onBondStored();
  static void onCalibTick(void* arg);

  Deps d_{};
  uint8_t own_addr_type_ = 0;
  uint16_t state_handle_ = 0;
  uint16_t printer_handle_ = 0;
  uint16_t power_handle_ = 0;
  uint16_t cmd_handle_ = 0;
  uint16_t evt_handle_ = 0;
  uint16_t history_handle_ = 0;

  mutable SemaphoreHandle_t conn_mutex_ = nullptr;
  StaticSemaphore_t conn_mutex_buf_{};
  Conn conns_[kMaxConns]{};

  SemaphoreHandle_t tx_mutex_ = nullptr;  // keeps EVT fragments of one message together
  StaticSemaphore_t tx_mutex_buf_{};
  uint8_t next_msg_id_ = 0;

  std::atomic<bool> pairing_window_{false};
  std::atomic<bool> fast_adv_{true};
  std::atomic<bool> calib_stream_{false};
  std::atomic<bool> history_cancel_{false};
  uint32_t calib_stream_until_ms_ = 0;

  void* fast_adv_timer_ = nullptr;
  void* pairing_timer_ = nullptr;
  void* calib_timer_ = nullptr;

  // The app sends several commands right after connecting (config, info, history, spool binding).
  static constexpr std::size_t kInboundDepth = 8;
  QueueHandle_t inbound_ = nullptr;
  StaticQueue_t inbound_buf_{};
  uint8_t inbound_storage_[kInboundDepth * sizeof(Inbound)]{};

  QueueHandle_t reply_ = nullptr;
  StaticQueue_t reply_buf_{};
  uint8_t reply_storage_[sizeof(CommandResult)]{};
  CommandResult result_{};
  Inbound current_{};
  char response_[1280] = {};

  static constexpr uint32_t kStackBytes = 6144;
  StaticTask_t worker_buf_{};
  StackType_t worker_stack_[kStackBytes]{};
  TaskHandle_t worker_ = nullptr;
};

}  // namespace fsense::services
