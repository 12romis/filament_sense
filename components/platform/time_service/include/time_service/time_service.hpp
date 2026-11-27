#pragma once

// SNTP (pool.ntp.org, time.google.com) + POSIX TZ from config. SNTP keeps retrying in the
// background, so start() can run before Wi-Fi is up.

#include <cstddef>
#include <cstdint>

#include "esp_err.h"

namespace fsense::platform {

class TimeService {
 public:
  esp_err_t start(const char* tz);
  void setTimezone(const char* tz);

  static bool synced();
  static uint32_t nowEpoch();  // 0 until synced

  // "2026-11-27 14:03" in local time; "n/a" for 0.
  static std::size_t formatLocal(uint32_t epoch, char* buf, std::size_t cap);

 private:
  bool started_ = false;
};

}  // namespace fsense::platform
