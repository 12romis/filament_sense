#include "history_log/history_log.hpp"

#include <new>

#include "esp_log.h"
#include "esp_partition.h"

namespace fsense::platform {
namespace {

constexpr const char* kTag = "fs.history";
constexpr esp_partition_subtype_t kSubtype = static_cast<esp_partition_subtype_t>(0x40);

}  // namespace

class HistoryLog::PartitionFlash : public history::FlashIO {
 public:
  explicit PartitionFlash(const esp_partition_t* p) : part_(p) {}
  bool read(uint32_t off, void* dst, std::size_t len) override {
    return esp_partition_read(part_, off, dst, len) == ESP_OK;
  }
  bool write(uint32_t off, const void* src, std::size_t len) override {
    return esp_partition_write(part_, off, src, len) == ESP_OK;
  }
  bool eraseSector(uint32_t off) override {
    return esp_partition_erase_range(part_, off, history::Ring::kSectorSize) == ESP_OK;
  }

 private:
  const esp_partition_t* part_;
};

esp_err_t HistoryLog::init() {
  const esp_partition_t* part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, kSubtype, "history");
  if (part == nullptr) {
    ESP_LOGE(kTag, "partition 'history' not found");
    return ESP_ERR_NOT_FOUND;
  }
  mutex_ = xSemaphoreCreateMutexStatic(&mutex_buf_);
  // Long-lived singletons: the ring holds a 4 KB sector buffer, keep it off task stacks.
  static PartitionFlash flash(part);
  static history::Ring ring(flash, part->size);
  flash_ = &flash;
  if (!ring.mount()) {
    ESP_LOGE(kTag, "mount failed");
    return ESP_FAIL;
  }
  ring_ = &ring;
  ESP_LOGI(kTag, "ready: %lu records (capacity %lu)", static_cast<unsigned long>(ring.count()),
           static_cast<unsigned long>(ring.capacity()));
  return ESP_OK;
}

esp_err_t HistoryLog::append(const protocol::HistoryRecord& record) {
  if (ring_ == nullptr) return ESP_ERR_INVALID_STATE;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const bool ok = ring_->append(record);
  xSemaphoreGive(mutex_);
  return ok ? ESP_OK : ESP_FAIL;
}

HistoryLog::Info HistoryLog::info() {
  Info i;
  if (ring_ == nullptr) return i;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  i.count = ring_->count();
  i.oldest = ring_->oldestTs();
  i.newest = ring_->newestTs();
  i.capacity = ring_->capacity();
  xSemaphoreGive(mutex_);
  return i;
}

uint32_t HistoryLog::countSince(uint32_t since) {
  if (ring_ == nullptr) return 0;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const uint32_t n = ring_->countSince(since);
  xSemaphoreGive(mutex_);
  return n;
}

void HistoryLog::forEach(uint32_t since, history::Ring::Visitor visitor, void* ctx) {
  if (ring_ == nullptr) return;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  ring_->forEach(since, visitor, ctx);
  xSemaphoreGive(mutex_);
}

esp_err_t HistoryLog::clear() {
  if (ring_ == nullptr) return ESP_ERR_INVALID_STATE;
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const bool ok = ring_->clear();
  xSemaphoreGive(mutex_);
  return ok ? ESP_OK : ESP_FAIL;
}

}  // namespace fsense::platform
