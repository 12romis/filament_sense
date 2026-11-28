#include "notifier/notifier.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"

namespace fsense::services {
namespace {

constexpr const char* kTag = "fs.notify";
constexpr UBaseType_t kPriority = 3;
constexpr int kHttpTimeoutMs = 10000;
constexpr int kMaxAttempts = 4;
constexpr uint32_t kRetryDelayMs[kMaxAttempts] = {0, 2000, 10000, 30000};
constexpr uint32_t kNetworkWaitMaxMs = 30 * 60 * 1000;  // drop messages older than this without network
constexpr uint32_t kMinIntervalMs = 1100;               // Telegram: ~1 message/s per chat

// Telegram explains rejections in the body ("Forbidden: bot can't send messages to bots").
struct ErrorBody {
  char text[160];
  std::size_t len;
};

esp_err_t onHttpEvent(esp_http_client_event_t* evt) {
  auto* body = static_cast<ErrorBody*>(evt->user_data);
  if (evt->event_id == HTTP_EVENT_ON_DATA && body != nullptr && evt->data_len > 0) {
    const std::size_t room = sizeof(body->text) - 1 - body->len;
    const std::size_t n = std::min(room, static_cast<std::size_t>(evt->data_len));
    std::memcpy(body->text + body->len, evt->data, n);
    body->len += n;
    body->text[body->len] = '\0';
  }
  return ESP_OK;
}

}  // namespace

esp_err_t Notifier::start(const domain::TelegramSection& config) {
  if (task_ != nullptr) return ESP_ERR_INVALID_STATE;
  mutex_ = xSemaphoreCreateMutexStatic(&mutex_buf_);
  config_ = config;
  queue_ = xQueueCreateStatic(kQueueDepth, sizeof(Message), queue_storage_, &queue_buf_);
  task_ = xTaskCreateStatic(&Notifier::taskEntry, "notifier", kStackBytes, this, kPriority, stack_, &task_buf_);
  return task_ != nullptr ? ESP_OK : ESP_FAIL;
}

void Notifier::configure(const domain::TelegramSection& config) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  config_ = config;
  xSemaphoreGive(mutex_);
}

bool Notifier::send(const char* text) {
  if (queue_ == nullptr || text == nullptr || text[0] == '\0') return false;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const bool enabled = config_.enabled;
  xSemaphoreGive(mutex_);
  if (!enabled) return false;

  // Message is too big for the caller's stack; copy straight into the queue slot.
  auto msg = std::make_unique<Message>();
  std::snprintf(msg->text, sizeof(msg->text), "%s", text);
  if (xQueueSend(queue_, msg.get(), 0) != pdTRUE) {
    ESP_LOGW(kTag, "queue full, message dropped");
    failed_++;
    return false;
  }
  return true;
}

void Notifier::taskEntry(void* arg) { static_cast<Notifier*>(arg)->run(); }

void Notifier::run() {
  auto msg = std::make_unique<Message>();
  TickType_t last_send = 0;
  for (;;) {
    if (xQueueReceive(queue_, msg.get(), portMAX_DELAY) != pdTRUE) continue;

    const TickType_t queued_at = xTaskGetTickCount();
    while (!network_up_.load() && (xTaskGetTickCount() - queued_at) < pdMS_TO_TICKS(kNetworkWaitMaxMs)) {
      vTaskDelay(pdMS_TO_TICKS(1000));
    }

    bool ok = false;
    for (int attempt = 0; attempt < kMaxAttempts && !ok; ++attempt) {
      if (kRetryDelayMs[attempt] > 0) vTaskDelay(pdMS_TO_TICKS(kRetryDelayMs[attempt]));
      const TickType_t since = xTaskGetTickCount() - last_send;
      if (since < pdMS_TO_TICKS(kMinIntervalMs)) vTaskDelay(pdMS_TO_TICKS(kMinIntervalMs) - since);
      if (!network_up_.load()) continue;
      ok = deliver(msg->text);
      last_send = xTaskGetTickCount();
    }
    if (ok) {
      sent_++;
    } else {
      failed_++;
      ESP_LOGW(kTag, "message dropped after %d attempts", kMaxAttempts);
    }
  }
}

bool Notifier::deliver(const char* text) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const domain::TelegramSection cfg = config_;
  xSemaphoreGive(mutex_);
  if (!cfg.enabled || domain::strEmpty(cfg.token) || domain::strEmpty(cfg.chat)) return false;

  char url[160];
  std::snprintf(url, sizeof(url), "https://api.telegram.org/bot%s/sendMessage", cfg.token.data());

  cJSON* body = cJSON_CreateObject();
  cJSON_AddStringToObject(body, "chat_id", cfg.chat.data());
  cJSON_AddStringToObject(body, "text", text);
  cJSON_AddTrueToObject(body, "disable_web_page_preview");
  char* payload = cJSON_PrintUnformatted(body);
  cJSON_Delete(body);
  if (payload == nullptr) return false;

  ErrorBody body_buf{};
  esp_http_client_config_t http{};
  http.url = url;
  http.event_handler = onHttpEvent;
  http.user_data = &body_buf;
  http.method = HTTP_METHOD_POST;
  http.timeout_ms = kHttpTimeoutMs;
  http.crt_bundle_attach = esp_crt_bundle_attach;
  esp_http_client_handle_t client = esp_http_client_init(&http);
  bool ok = false;
  if (client != nullptr) {
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, payload, static_cast<int>(std::strlen(payload)));
    const esp_err_t err = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    ok = err == ESP_OK && status >= 200 && status < 300;
    // Never log the URL: it contains the bot token.
    if (!ok) {
      // The body never contains the token, unlike the URL.
      ESP_LOGW(kTag, "send failed: %s, http %d %s", esp_err_to_name(err), status, body_buf.text);
    }
    esp_http_client_cleanup(client);
  }
  cJSON_free(payload);
  return ok;
}

}  // namespace fsense::services
