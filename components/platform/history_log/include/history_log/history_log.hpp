#pragma once

// History journal on the raw 'history' partition (contract v2 §7, ADR 0007).
// Thread-safe wrapper around history::Ring: app_core appends, ble_gateway reads during sync.

#include <cstdint>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "history_ring/history_ring.hpp"

namespace fsense::platform {

class HistoryLog {
 public:
  struct Info {
    uint32_t count = 0;
    uint32_t oldest = 0;
    uint32_t newest = 0;
    uint32_t capacity = 0;
  };

  esp_err_t init();
  bool ready() const { return ring_ != nullptr; }

  esp_err_t append(const protocol::HistoryRecord& record);
  Info info();
  uint32_t countSince(uint32_t since);
  // Holds the lock for the whole walk; keep the visitor short (no blocking I/O while it runs
  // longer than a few hundred ms).
  void forEach(uint32_t since, history::Ring::Visitor visitor, void* ctx);
  esp_err_t clear();

 private:
  class PartitionFlash;

  SemaphoreHandle_t mutex_ = nullptr;
  StaticSemaphore_t mutex_buf_{};
  PartitionFlash* flash_ = nullptr;
  history::Ring* ring_ = nullptr;
};

}  // namespace fsense::platform
