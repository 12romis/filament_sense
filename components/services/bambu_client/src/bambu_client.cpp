#include "bambu_client/bambu_client.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "bambu_codec/bambu_codec.hpp"
#include "esp_log.h"
#include "esp_mac.h"
#include "mqtt_client.h"

namespace fsense::services {
namespace {

constexpr const char* kTag = "fs.bambu";
constexpr int kPort = 8883;

esp_mqtt_client_handle_t handle(void* p) { return static_cast<esp_mqtt_client_handle_t>(p); }

}  // namespace

void BambuClient::setCallbacks(ReportCallback on_report, LinkCallback on_link, void* ctx) {
  on_report_ = on_report;
  on_link_ = on_link;
  ctx_ = ctx;
}

void BambuClient::stop() {
  if (client_ == nullptr) return;
  esp_mqtt_client_stop(handle(client_));
  esp_mqtt_client_destroy(handle(client_));
  client_ = nullptr;
  if (connected_.exchange(false) && on_link_ != nullptr) on_link_(false, ctx_);
}

esp_err_t BambuClient::apply(const domain::BambuSection& cfg) {
  stop();
  if (!cfg.enabled || domain::strEmpty(cfg.host) || domain::strEmpty(cfg.serial) || domain::strEmpty(cfg.code)) {
    ESP_LOGI(kTag, "disabled or incomplete config");
    return ESP_OK;
  }
  if (rx_buf_ == nullptr) {
    rx_buf_ = static_cast<char*>(std::malloc(kMaxMessage + 1));  // once, never freed
    if (rx_buf_ == nullptr) return ESP_ERR_NO_MEM;
  }

  std::snprintf(report_topic_, sizeof(report_topic_), "device/%s/report", cfg.serial.data());
  std::snprintf(request_topic_, sizeof(request_topic_), "device/%s/request", cfg.serial.data());
  char uri[96];
  std::snprintf(uri, sizeof(uri), "mqtts://%s:%d", cfg.host.data(), kPort);
  uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char client_id[40];
  std::snprintf(client_id, sizeof(client_id), "filamentsense-%02X%02X%02X", mac[3], mac[4], mac[5]);

  // The printer uses a self-signed certificate: no CA is given, and esp-tls is built with
  // CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY (LAN only, same as the Arduino --insecure mode).
  esp_mqtt_client_config_t mc{};
  mc.broker.address.uri = uri;
  mc.broker.verification.skip_cert_common_name_check = true;
  mc.credentials.username = "bblp";
  mc.credentials.client_id = client_id;
  mc.credentials.authentication.password = cfg.code.data();
  mc.session.keepalive = 60;
  mc.network.reconnect_timeout_ms = 10000;
  mc.network.timeout_ms = 10000;
  mc.buffer.size = 4096;
  mc.buffer.out_size = 1024;
  mc.task.stack_size = 8192;

  esp_mqtt_client_handle_t client = esp_mqtt_client_init(&mc);  // copies all strings
  if (client == nullptr) return ESP_FAIL;
  esp_mqtt_client_register_event(client, MQTT_EVENT_ANY,
                                 reinterpret_cast<esp_event_handler_t>(&BambuClient::onEvent), this);
  const esp_err_t err = esp_mqtt_client_start(client);
  if (err != ESP_OK) {
    esp_mqtt_client_destroy(client);
    return err;
  }
  client_ = client;
  ESP_LOGI(kTag, "connecting to %s", cfg.host.data());
  return ESP_OK;
}

bool BambuClient::publish(const char* json) {
  if (client_ == nullptr || !connected_.load() || json == nullptr) return false;
  const int id = esp_mqtt_client_publish(handle(client_), request_topic_, json, 0, 0, 0);
  if (id < 0) ESP_LOGW(kTag, "publish failed");
  return id >= 0;
}

void BambuClient::onEvent(void* arg, const char*, int32_t id, void* data) {
  auto* self = static_cast<BambuClient*>(arg);
  auto* event = static_cast<esp_mqtt_event_handle_t>(data);
  switch (static_cast<esp_mqtt_event_id_t>(id)) {
    case MQTT_EVENT_CONNECTED: {
      ESP_LOGI(kTag, "connected");
      esp_mqtt_client_subscribe(event->client, self->report_topic_, 0);
      self->connected_ = true;
      if (self->on_link_ != nullptr) self->on_link_(true, self->ctx_);
      char pushall[128];
      if (bambu::buildPushall(pushall, sizeof(pushall)) > 0) self->publish(pushall);  // fill the cache
      break;
    }
    case MQTT_EVENT_DISCONNECTED:
      if (self->connected_.exchange(false)) {
        ESP_LOGW(kTag, "disconnected");
        if (self->on_link_ != nullptr) self->on_link_(false, self->ctx_);
      }
      break;
    case MQTT_EVENT_DATA:
      self->handleData(event);
      break;
    case MQTT_EVENT_ERROR:
      ESP_LOGW(kTag, "mqtt error");
      break;
    default:
      break;
  }
}

void BambuClient::handleData(const void* raw_event) {
  const auto* e = static_cast<const esp_mqtt_event_t*>(raw_event);
  if (e->current_data_offset == 0) {
    rx_len_ = 0;
    rx_overflow_ = static_cast<std::size_t>(e->total_data_len) > kMaxMessage;
    if (rx_overflow_) ESP_LOGW(kTag, "message of %d bytes skipped", e->total_data_len);
  }
  if (rx_overflow_ || rx_buf_ == nullptr) return;
  std::memcpy(rx_buf_ + rx_len_, e->data, static_cast<std::size_t>(e->data_len));
  rx_len_ += static_cast<std::size_t>(e->data_len);
  if (rx_len_ < static_cast<std::size_t>(e->total_data_len)) return;

  rx_buf_[rx_len_] = '\0';
  auto report = std::make_unique<domain::BambuReport>();
  if (bambu::parseReport(rx_buf_, rx_len_, *report) && on_report_ != nullptr) {
    on_report_(*report, ctx_);
  }
}

}  // namespace fsense::services
