#pragma once

// esp-mqtt client for the Bambu P1S LAN broker (mqtts://<host>:8883, user "bblp",
// password = access code). Reports are reassembled, parsed in the MQTT task and handed to
// the callback as domain::BambuReport; app_core owns all printer state.

#include <atomic>
#include <cstddef>

#include "domain/config_model.hpp"
#include "domain/printer_monitor.hpp"
#include "esp_err.h"

namespace fsense::services {

class BambuClient {
 public:
  using ReportCallback = void (*)(const domain::BambuReport& report, void* ctx);
  using LinkCallback = void (*)(bool up, void* ctx);

  void setCallbacks(ReportCallback on_report, LinkCallback on_link, void* ctx);

  // Stops the current client and starts a new one when enabled and complete.
  esp_err_t apply(const domain::BambuSection& config);

  bool connected() const { return connected_.load(); }

  // Publishes to device/<serial>/request. Thread-safe; false when not connected.
  bool publish(const char* json);

 private:
  static void onEvent(void* arg, const char* base, int32_t id, void* data);
  void handleData(const void* event);
  void stop();

  ReportCallback on_report_ = nullptr;
  LinkCallback on_link_ = nullptr;
  void* ctx_ = nullptr;

  void* client_ = nullptr;  // esp_mqtt_client_handle_t
  std::atomic<bool> connected_{false};
  char report_topic_[64] = {};
  char request_topic_[64] = {};

  // Full push_status messages are several KB and arrive in chunks.
  static constexpr std::size_t kMaxMessage = 16 * 1024;
  char* rx_buf_ = nullptr;
  std::size_t rx_len_ = 0;
  bool rx_overflow_ = false;
};

}  // namespace fsense::services
