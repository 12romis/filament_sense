#pragma once

// Telegram sender task (ADR 0004): callers enqueue text and return immediately; TLS and
// retries happen here so nothing else ever blocks on the network.

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "domain/config_model.hpp"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

namespace fsense::services {

class Notifier {
 public:
  static constexpr std::size_t kMaxText = 768;  // UTF-8 bytes; Cyrillic takes 2 per letter

  esp_err_t start(const domain::TelegramSection& config);
  void configure(const domain::TelegramSection& config);
  void setNetworkUp(bool up) { network_up_.store(up); }

  // false when Telegram is disabled or the queue is full.
  bool send(const char* text);

  uint32_t sentCount() const { return sent_.load(); }
  uint32_t failedCount() const { return failed_.load(); }

 private:
  struct Message {
    char text[kMaxText];
  };

  static void taskEntry(void* arg);
  void run();
  bool deliver(const char* text);

  mutable SemaphoreHandle_t mutex_ = nullptr;
  StaticSemaphore_t mutex_buf_{};
  domain::TelegramSection config_{};
  std::atomic<bool> network_up_{false};
  std::atomic<uint32_t> sent_{0};
  std::atomic<uint32_t> failed_{0};

  static constexpr std::size_t kQueueDepth = 6;
  QueueHandle_t queue_ = nullptr;
  StaticQueue_t queue_buf_{};
  uint8_t queue_storage_[kQueueDepth * sizeof(Message)]{};

  static constexpr uint32_t kStackBytes = 8192;  // TLS handshake runs on this stack
  StaticTask_t task_buf_{};
  StackType_t stack_[kStackBytes]{};
  TaskHandle_t task_ = nullptr;
};

}  // namespace fsense::services
