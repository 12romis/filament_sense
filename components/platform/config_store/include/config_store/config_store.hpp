#pragma once

// Typed NVS persistence (ADR 0008) + one-time migration of the Arduino firmware keys.
// Every call opens and closes its own NVS handle, so the store is safe to use from any task.

#include <cstddef>
#include <cstdint>

#include "domain/calibration.hpp"
#include "domain/config_model.hpp"
#include "domain/spool_ledger.hpp"
#include "esp_err.h"

namespace fsense::platform {

// Spool id given to the spool migrated from the Arduino firmware; the app re-binds it.
inline constexpr uint32_t kLegacySpoolId = 0xFFFFFFFFU;

struct MigrationReport {
  bool ran = false;            // migration executed during this boot
  bool legacy_found = false;   // Arduino namespace existed
  bool calibration = false;
  bool spool = false;
  bool mqtt_host = false;
  bool files = false;
  bool alert_flags = false;
};

class ConfigStore {
 public:
  // Requires nvs_flash_init() first. Runs the Arduino migration once.
  esp_err_t init();

  // Missing or incompatible stored config -> defaults (ESP_ERR_NOT_FOUND is returned).
  esp_err_t loadConfig(domain::DeviceConfig& out) const;
  esp_err_t saveConfig(const domain::DeviceConfig& config) const;

  esp_err_t loadCalibration(domain::Calibration& out) const;
  esp_err_t saveCalibration(const domain::Calibration& cal) const;
  esp_err_t eraseCalibration() const;

  esp_err_t loadSpool(domain::ActiveSpool& out) const;  // ESP_ERR_NOT_FOUND when none
  esp_err_t saveSpool(const domain::ActiveSpool& spool) const;
  esp_err_t clearSpool() const;

  // Print in progress: idle weight before it started, so "used X g" survives a reboot mid-print.
  struct PrintStart {
    char file[96];
    float start_gross_g;
    uint32_t start_epoch;  // 0 when the clock was not synced
  };
  esp_err_t loadPrintStart(PrintStart& out) const;  // ESP_ERR_NOT_FOUND when none
  esp_err_t savePrintStart(const PrintStart& start) const;
  esp_err_t clearPrintStart() const;

  esp_err_t loadAlertMask(uint8_t& out) const;
  esp_err_t saveAlertMask(uint8_t mask) const;

  // Recent print files as two JSON string arrays (see bambu_codec::encodeFileNames).
  esp_err_t loadFiles(char* names, std::size_t names_cap, char* urls, std::size_t urls_cap) const;
  esp_err_t saveFiles(const char* names, const char* urls) const;

  const MigrationReport& migration() const { return migration_; }

 private:
  esp_err_t migrateFromArduino();
  void purgeLegacy();

  MigrationReport migration_{};
};

}  // namespace fsense::platform
