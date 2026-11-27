#include "time_service/time_service.hpp"

#include <cstdio>
#include <cstdlib>
#include <ctime>

#include "esp_log.h"
#include "esp_netif_sntp.h"

namespace fsense::platform {
namespace {

constexpr const char* kTag = "fs.time";
constexpr time_t kMinValidEpoch = 1700000000;

}  // namespace

esp_err_t TimeService::start(const char* tz) {
  setTimezone(tz);
  if (started_) return ESP_OK;
  esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
      2, ESP_SNTP_SERVER_LIST("pool.ntp.org", "time.google.com"));
  const esp_err_t err = esp_netif_sntp_init(&cfg);
  started_ = err == ESP_OK;
  return err;
}

void TimeService::setTimezone(const char* tz) {
  if (tz == nullptr || tz[0] == '\0') return;
  setenv("TZ", tz, 1);
  tzset();
  ESP_LOGI(kTag, "timezone %s", tz);
}

bool TimeService::synced() { return time(nullptr) >= kMinValidEpoch; }

uint32_t TimeService::nowEpoch() { return synced() ? static_cast<uint32_t>(time(nullptr)) : 0; }

std::size_t TimeService::formatLocal(uint32_t epoch, char* buf, std::size_t cap) {
  if (cap == 0) return 0;
  if (epoch == 0) return static_cast<std::size_t>(std::snprintf(buf, cap, "n/a"));
  const time_t t = static_cast<time_t>(epoch);
  struct tm tm_local {};
  localtime_r(&t, &tm_local);
  return std::strftime(buf, cap, "%Y-%m-%d %H:%M", &tm_local);
}

}  // namespace fsense::platform
