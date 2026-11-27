#include "wifi_manager/wifi_manager.hpp"

#include <algorithm>
#include <cstring>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"

namespace fsense::platform {
namespace {

constexpr const char* kTag = "fs.wifi";
constexpr uint32_t kBackoffMinMs = 1000;
constexpr uint32_t kBackoffMaxMs = 60000;

}  // namespace

esp_err_t WifiManager::init(LinkCallback cb, void* ctx) {
  cb_ = cb;
  cb_ctx_ = ctx;

  esp_err_t err = esp_netif_init();
  if (err != ESP_OK) return err;
  err = esp_event_loop_create_default();
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return err;
  esp_netif_t* netif = esp_netif_create_default_wifi_sta();
  esp_netif_set_hostname(netif, "filamentsense");

  wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
  err = esp_wifi_init(&init_cfg);
  if (err != ESP_OK) return err;
  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  esp_wifi_set_mode(WIFI_MODE_STA);

  esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                             reinterpret_cast<esp_event_handler_t>(&WifiManager::onEvent), this);
  esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                             reinterpret_cast<esp_event_handler_t>(&WifiManager::onEvent), this);

  esp_timer_create_args_t timer_args{};
  timer_args.callback = &WifiManager::onRetryTimer;
  timer_args.arg = this;
  timer_args.name = "wifi_retry";
  esp_timer_handle_t timer = nullptr;
  err = esp_timer_create(&timer_args, &timer);
  retry_timer_ = timer;
  return err;
}

esp_err_t WifiManager::apply(const domain::WifiSection& wifi) {
  esp_timer_stop(static_cast<esp_timer_handle_t>(retry_timer_));
  if (started_) {
    enabled_ = false;
    esp_wifi_disconnect();
    esp_wifi_stop();
    started_ = false;
  }
  if (domain::strEmpty(wifi.ssid)) {
    ESP_LOGI(kTag, "not configured, Wi-Fi off");
    return ESP_OK;
  }

  wifi_config_t cfg{};
  std::memcpy(cfg.sta.ssid, wifi.ssid.data(), std::min(sizeof(cfg.sta.ssid), wifi.ssid.size()));
  std::memcpy(cfg.sta.password, wifi.pass.data(), std::min(sizeof(cfg.sta.password), wifi.pass.size()));
  cfg.sta.threshold.authmode = domain::strEmpty(wifi.pass) ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
  cfg.sta.pmf_cfg.capable = true;
  esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
  if (err != ESP_OK) return err;

  backoff_ms_ = kBackoffMinMs;
  enabled_ = true;
  err = esp_wifi_start();  // WIFI_EVENT_STA_START -> connect
  started_ = err == ESP_OK;
  ESP_LOGI(kTag, "connecting to \"%s\"", wifi.ssid.data());
  return err;
}

int WifiManager::rssi() const {
  int value = 0;
  if (!connected_ || esp_wifi_sta_get_rssi(&value) != ESP_OK) return 0;
  return value;
}

void WifiManager::scheduleRetry() {
  if (!enabled_) return;
  esp_timer_stop(static_cast<esp_timer_handle_t>(retry_timer_));
  esp_timer_start_once(static_cast<esp_timer_handle_t>(retry_timer_), static_cast<uint64_t>(backoff_ms_) * 1000);
  ESP_LOGI(kTag, "retry in %lu s", static_cast<unsigned long>(backoff_ms_ / 1000));
  backoff_ms_ = std::min(backoff_ms_ * 2, kBackoffMaxMs);
}

void WifiManager::onRetryTimer(void* arg) {
  auto* self = static_cast<WifiManager*>(arg);
  if (self->enabled_) esp_wifi_connect();
}

void WifiManager::onEvent(void* arg, const char* base, int32_t id, void* data) {
  auto* self = static_cast<WifiManager*>(arg);
  if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
    esp_wifi_connect();
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    const auto* info = static_cast<const wifi_event_sta_disconnected_t*>(data);
    const bool was_up = self->connected_.exchange(false);
    ESP_LOGW(kTag, "disconnected, reason=%d", info != nullptr ? info->reason : -1);
    if (was_up && self->cb_ != nullptr) self->cb_(false, self->cb_ctx_);
    self->scheduleRetry();
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    const auto* ev = static_cast<const ip_event_got_ip_t*>(data);
    ESP_LOGI(kTag, "connected, ip=" IPSTR, IP2STR(&ev->ip_info.ip));
    self->backoff_ms_ = kBackoffMinMs;
    self->connected_ = true;
    if (self->cb_ != nullptr) self->cb_(true, self->cb_ctx_);
  }
}

}  // namespace fsense::platform
