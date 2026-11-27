#pragma once

// Event-driven Wi-Fi station with exponential reconnect backoff (1 s .. 60 s).
// Credentials come from DeviceConfig (NVS), never from the driver's own flash storage.

#include <atomic>
#include <cstdint>

#include "domain/config_model.hpp"
#include "esp_err.h"

namespace fsense::platform {

class WifiManager {
 public:
  using LinkCallback = void (*)(bool up, void* ctx);

  // Creates netif, default event loop and the Wi-Fi driver; does not connect.
  esp_err_t init(LinkCallback cb, void* ctx);

  // Empty SSID stops the station (device then works over BLE only).
  esp_err_t apply(const domain::WifiSection& wifi);

  bool connected() const { return connected_.load(); }
  int rssi() const;  // 0 when not connected

 private:
  static void onEvent(void* arg, const char* base, int32_t id, void* data);
  static void onRetryTimer(void* arg);
  void scheduleRetry();

  LinkCallback cb_ = nullptr;
  void* cb_ctx_ = nullptr;
  void* retry_timer_ = nullptr;  // esp_timer_handle_t
  std::atomic<bool> connected_{false};
  std::atomic<bool> enabled_{false};
  uint32_t backoff_ms_ = 1000;
  bool started_ = false;
};

}  // namespace fsense::platform
