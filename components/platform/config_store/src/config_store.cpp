#include "config_store/config_store.hpp"

#include <cstring>
#include <memory>

#include "esp_log.h"
#include "nvs.h"

namespace fsense::platform {
namespace {

constexpr const char* kTag = "fs.cfg";

constexpr const char* kNsConfig = "fs_cfg";
constexpr const char* kNsCalib = "fs_cal";
constexpr const char* kNsSpool = "fs_spool";
constexpr const char* kNsFiles = "fs_files";
constexpr const char* kNsMeta = "fs_meta";

constexpr const char* kKeyConfig = "cfg";
constexpr const char* kKeyConfigVer = "cfg_v";
constexpr const char* kKeyOffset = "offset";
constexpr const char* kKeyUpg = "upg";
constexpr const char* kKeySpool = "spool";
constexpr const char* kKeyAlerts = "alerts";
constexpr const char* kKeyPrint = "print";
constexpr const char* kKeyMigrated = "migrated";
constexpr const char* kKeyFilesList = "list";
constexpr const char* kKeyFilesUrls = "urls";

// Arduino firmware (src/storage/FlashStore.cpp). Preferences::putFloat stores a 4-byte blob,
// putLong an i32, putLong64 an i64, putInt an i32, putBool a u8.
constexpr const char* kLegacyNs = "filamentsense";

// Schema v1 (before F8): the same sections without bluetti/power. Read once and migrated.
struct DeviceConfigV1 {
  domain::WifiSection wifi;
  domain::FixedStr<48> tz{};
  domain::TelegramSection telegram;
  domain::BambuSection bambu;
  domain::AlertsSection alerts;
  domain::ScaleSection scale;
  domain::PrinterSection printer;
  domain::CloudSection cloud;
  domain::BleSection ble;
};

// Explicit on-flash layout: independent of std::optional's representation.
struct PersistedSpool {
  uint8_t version = 1;
  uint8_t has_core = 0;
  uint16_t reserved = 0;
  uint32_t id = 0;
  char name[32] = {};
  float nominal_net_g = 0.0F;
  float core_g = 0.0F;
  float baseline_gross_g = 0.0F;
  uint32_t baseline_ts = 0;
};

class Handle {
 public:
  Handle(const char* ns, nvs_open_mode_t mode) { err_ = nvs_open(ns, mode, &h_); }
  ~Handle() {
    if (err_ == ESP_OK) nvs_close(h_);
  }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;

  esp_err_t err() const { return err_; }
  nvs_handle_t get() const { return h_; }
  esp_err_t commit() const { return nvs_commit(h_); }

 private:
  nvs_handle_t h_ = 0;
  esp_err_t err_ = ESP_FAIL;
};

template <typename T>
esp_err_t getBlob(nvs_handle_t h, const char* key, T& out) {
  size_t len = sizeof(T);
  const esp_err_t err = nvs_get_blob(h, key, &out, &len);
  if (err == ESP_OK && len != sizeof(T)) {
    return ESP_ERR_INVALID_SIZE;
  }
  return err;
}

esp_err_t getString(nvs_handle_t h, const char* key, char* buf, size_t cap) {
  size_t len = cap;
  return nvs_get_str(h, key, buf, &len);
}

}  // namespace

esp_err_t ConfigStore::init() {
  const esp_err_t err = migrateFromArduino();
  if (err == ESP_OK) purgeLegacy();
  return err;
}

// Everything the Arduino build kept in "filamentsense" now lives in fs_cal / fs_spool /
// fs_cfg / fs_files, so once the migration is marked done the old keys only eat space in the
// 20 KB NVS partition. Rolling back to the Arduino firmware (tag arduino-final) then starts
// without calibration.
void ConfigStore::purgeLegacy() {
  {
    Handle legacy(kLegacyNs, NVS_READONLY);
    if (legacy.err() != ESP_OK) return;  // namespace absent (never existed or already erased)
    nvs_iterator_t it = nullptr;
    const bool has_keys = nvs_entry_find_in_handle(legacy.get(), NVS_TYPE_ANY, &it) == ESP_OK;
    nvs_release_iterator(it);
    if (!has_keys) return;
  }
  Handle legacy(kLegacyNs, NVS_READWRITE);
  esp_err_t err = legacy.err();
  if (err == ESP_OK) err = nvs_erase_all(legacy.get());
  if (err == ESP_OK) err = legacy.commit();
  if (err == ESP_OK) {
    ESP_LOGI(kTag, "legacy Arduino data removed (namespace %s)", kLegacyNs);
  } else {
    ESP_LOGW(kTag, "legacy cleanup failed: %s", esp_err_to_name(err));
  }
}

esp_err_t ConfigStore::loadConfig(domain::DeviceConfig& out) const {
  out = domain::defaultConfig();
  Handle h(kNsConfig, NVS_READONLY);
  if (h.err() != ESP_OK) {
    return ESP_ERR_NOT_FOUND;
  }
  uint8_t version = 0;
  if (nvs_get_u8(h.get(), kKeyConfigVer, &version) != ESP_OK) return ESP_ERR_NOT_FOUND;
  if (version == 1) {
    // Keep Wi-Fi, Telegram, printer etc.; the new sections start at their defaults.
    auto v1 = std::make_unique<DeviceConfigV1>();
    if (getBlob(h.get(), kKeyConfig, *v1) != ESP_OK) return ESP_ERR_NOT_FOUND;
    auto migrated = std::make_unique<domain::DeviceConfig>(domain::defaultConfig());
    migrated->wifi = v1->wifi;
    migrated->tz = v1->tz;
    migrated->telegram = v1->telegram;
    migrated->bambu = v1->bambu;
    migrated->alerts = v1->alerts;
    migrated->scale = v1->scale;
    migrated->printer = v1->printer;
    migrated->cloud = v1->cloud;
    migrated->ble = v1->ble;
    if (domain::validate(*migrated) != nullptr) return ESP_ERR_INVALID_STATE;
    out = *migrated;
    const esp_err_t err = saveConfig(out);
    ESP_LOGI(kTag, "config migrated v1 -> v%u (%s)", domain::DeviceConfig::kSchemaVersion, esp_err_to_name(err));
    return ESP_OK;
  }
  if (version != domain::DeviceConfig::kSchemaVersion) {
    ESP_LOGW(kTag, "config schema v%u unsupported, using defaults", version);
    return ESP_ERR_NOT_FOUND;
  }
  // DeviceConfig is ~700 bytes: keep it off the caller's stack.
  auto stored = std::make_unique<domain::DeviceConfig>();
  if (getBlob(h.get(), kKeyConfig, *stored) != ESP_OK) {
    return ESP_ERR_NOT_FOUND;
  }
  if (domain::validate(*stored) != nullptr) {
    ESP_LOGW(kTag, "stored config invalid (%s), using defaults", domain::validate(*stored));
    return ESP_ERR_INVALID_STATE;
  }
  out = *stored;
  return ESP_OK;
}

esp_err_t ConfigStore::saveConfig(const domain::DeviceConfig& config) const {
  if (const char* why = domain::validate(config); why != nullptr) {
    ESP_LOGW(kTag, "refusing to save invalid config: %s", why);
    return ESP_ERR_INVALID_ARG;
  }
  Handle h(kNsConfig, NVS_READWRITE);
  if (h.err() != ESP_OK) return h.err();
  esp_err_t err = nvs_set_blob(h.get(), kKeyConfig, &config, sizeof(config));
  if (err == ESP_OK) err = nvs_set_u8(h.get(), kKeyConfigVer, domain::DeviceConfig::kSchemaVersion);
  if (err == ESP_OK) err = h.commit();
  return err;
}

esp_err_t ConfigStore::loadCalibration(domain::Calibration& out) const {
  Handle h(kNsCalib, NVS_READONLY);
  if (h.err() != ESP_OK) return ESP_ERR_NOT_FOUND;
  int32_t offset = 0;
  float upg = 0.0F;
  esp_err_t err = nvs_get_i32(h.get(), kKeyOffset, &offset);
  if (err == ESP_OK) err = getBlob(h.get(), kKeyUpg, upg);
  if (err != ESP_OK) return err;
  out = domain::Calibration{offset, upg};
  return out.valid() ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t ConfigStore::saveCalibration(const domain::Calibration& cal) const {
  if (!cal.valid()) return ESP_ERR_INVALID_ARG;
  Handle h(kNsCalib, NVS_READWRITE);
  if (h.err() != ESP_OK) return h.err();
  esp_err_t err = nvs_set_i32(h.get(), kKeyOffset, cal.offset_raw);
  if (err == ESP_OK) err = nvs_set_blob(h.get(), kKeyUpg, &cal.units_per_gram, sizeof(float));
  if (err == ESP_OK) err = h.commit();
  return err;
}

esp_err_t ConfigStore::eraseCalibration() const {
  Handle h(kNsCalib, NVS_READWRITE);
  if (h.err() != ESP_OK) return h.err();
  esp_err_t err = nvs_erase_all(h.get());
  if (err == ESP_OK) err = h.commit();
  return err;
}

esp_err_t ConfigStore::loadSpool(domain::ActiveSpool& out) const {
  Handle h(kNsSpool, NVS_READONLY);
  if (h.err() != ESP_OK) return ESP_ERR_NOT_FOUND;
  PersistedSpool p;
  const esp_err_t err = getBlob(h.get(), kKeySpool, p);
  if (err != ESP_OK) return err == ESP_ERR_NVS_NOT_FOUND ? ESP_ERR_NOT_FOUND : err;
  if (p.version != 1) return ESP_ERR_INVALID_VERSION;

  out = domain::ActiveSpool{};
  out.info.id = p.id;
  p.name[sizeof(p.name) - 1] = '\0';
  domain::assignStr(out.info.name, p.name);
  out.info.nominal_net_g = p.nominal_net_g;
  if (p.has_core != 0) out.info.core_g = p.core_g;
  out.baseline_gross_g = p.baseline_gross_g;
  out.baseline_ts = p.baseline_ts;
  return ESP_OK;
}

esp_err_t ConfigStore::saveSpool(const domain::ActiveSpool& spool) const {
  PersistedSpool p;
  p.id = spool.info.id;
  std::memcpy(p.name, spool.info.name.data(), sizeof(p.name));
  p.name[sizeof(p.name) - 1] = '\0';
  p.nominal_net_g = spool.info.nominal_net_g;
  p.has_core = spool.info.core_g.has_value() ? 1 : 0;
  p.core_g = spool.info.core_g.value_or(0.0F);
  p.baseline_gross_g = spool.baseline_gross_g;
  p.baseline_ts = spool.baseline_ts;

  Handle h(kNsSpool, NVS_READWRITE);
  if (h.err() != ESP_OK) return h.err();
  esp_err_t err = nvs_set_blob(h.get(), kKeySpool, &p, sizeof(p));
  if (err == ESP_OK) err = h.commit();
  return err;
}

esp_err_t ConfigStore::clearSpool() const {
  Handle h(kNsSpool, NVS_READWRITE);
  if (h.err() != ESP_OK) return h.err();
  esp_err_t err = nvs_erase_key(h.get(), kKeySpool);
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = nvs_erase_key(h.get(), kKeyAlerts);
  if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
  if (err == ESP_OK) err = h.commit();
  return err;
}

esp_err_t ConfigStore::loadPrintStart(PrintStart& out) const {
  Handle h(kNsSpool, NVS_READONLY);
  if (h.err() != ESP_OK) return ESP_ERR_NOT_FOUND;
  size_t len = sizeof(out);
  const esp_err_t err = nvs_get_blob(h.get(), kKeyPrint, &out, &len);
  if (err != ESP_OK) return err;
  if (len != sizeof(out)) return ESP_ERR_INVALID_SIZE;
  out.file[sizeof(out.file) - 1] = '\0';
  return ESP_OK;
}

esp_err_t ConfigStore::savePrintStart(const PrintStart& start) const {
  Handle h(kNsSpool, NVS_READWRITE);
  if (h.err() != ESP_OK) return h.err();
  esp_err_t err = nvs_set_blob(h.get(), kKeyPrint, &start, sizeof(start));
  if (err == ESP_OK) err = h.commit();
  return err;
}

esp_err_t ConfigStore::clearPrintStart() const {
  Handle h(kNsSpool, NVS_READWRITE);
  if (h.err() != ESP_OK) return h.err();
  esp_err_t err = nvs_erase_key(h.get(), kKeyPrint);
  if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
  if (err == ESP_OK) err = h.commit();
  return err;
}

esp_err_t ConfigStore::loadAlertMask(uint8_t& out) const {
  Handle h(kNsSpool, NVS_READONLY);
  if (h.err() != ESP_OK) return ESP_ERR_NOT_FOUND;
  return nvs_get_u8(h.get(), kKeyAlerts, &out);
}

esp_err_t ConfigStore::saveAlertMask(uint8_t mask) const {
  Handle h(kNsSpool, NVS_READWRITE);
  if (h.err() != ESP_OK) return h.err();
  esp_err_t err = nvs_set_u8(h.get(), kKeyAlerts, mask);
  if (err == ESP_OK) err = h.commit();
  return err;
}

esp_err_t ConfigStore::loadFiles(char* names, std::size_t names_cap, char* urls, std::size_t urls_cap) const {
  Handle h(kNsFiles, NVS_READONLY);
  if (h.err() != ESP_OK) return ESP_ERR_NOT_FOUND;
  esp_err_t err = getString(h.get(), kKeyFilesList, names, names_cap);
  if (err != ESP_OK) return err;
  if (getString(h.get(), kKeyFilesUrls, urls, urls_cap) != ESP_OK && urls_cap > 0) urls[0] = '\0';
  return ESP_OK;
}

esp_err_t ConfigStore::saveFiles(const char* names, const char* urls) const {
  Handle h(kNsFiles, NVS_READWRITE);
  if (h.err() != ESP_OK) return h.err();
  esp_err_t err = nvs_set_str(h.get(), kKeyFilesList, names);
  if (err == ESP_OK) err = nvs_set_str(h.get(), kKeyFilesUrls, urls);
  if (err == ESP_OK) err = h.commit();
  return err;
}

esp_err_t ConfigStore::migrateFromArduino() {
  {
    Handle meta(kNsMeta, NVS_READONLY);
    uint8_t done = 0;
    if (meta.err() == ESP_OK && nvs_get_u8(meta.get(), kKeyMigrated, &done) == ESP_OK && done == 1) {
      return ESP_OK;
    }
  }
  migration_.ran = true;

  Handle legacy(kLegacyNs, NVS_READONLY);
  migration_.legacy_found = legacy.err() == ESP_OK;
  if (migration_.legacy_found) {
    const nvs_handle_t lh = legacy.get();

    // Calibration
    float upg = 0.0F;
    int32_t offset = 0;
    domain::Calibration existing;
    if (getBlob(lh, "UnitsPerGram", upg) == ESP_OK && nvs_get_i32(lh, "hx711TareOffset", &offset) == ESP_OK &&
        loadCalibration(existing) != ESP_OK) {
      const domain::Calibration cal{offset, upg};
      migration_.calibration = cal.valid() && saveCalibration(cal) == ESP_OK;
    }

    // Active spool (Arduino had exactly one baseline)
    float baseline = 0.0F;
    domain::ActiveSpool current;
    if (getBlob(lh, "baselineWeight", baseline) == ESP_OK && baseline > 0.0F &&
        loadSpool(current) != ESP_OK) {
      domain::ActiveSpool spool;
      spool.info.id = kLegacySpoolId;
      domain::assignStr(spool.info.name, "Legacy spool");
      int32_t nominal = 0;
      spool.info.nominal_net_g =
          (nvs_get_i32(lh, "nominalWeight", &nominal) == ESP_OK && nominal > 0) ? static_cast<float>(nominal)
                                                                                : 1000.0F;
      spool.baseline_gross_g = baseline;
      int64_t ts = 0;
      if (nvs_get_i64(lh, "baselineTime", &ts) == ESP_OK && ts > 0) {
        spool.baseline_ts = static_cast<uint32_t>(ts);
      }
      migration_.spool = saveSpool(spool) == ESP_OK;

      // Thresholds changed (500/100/10 -> 300/100): only an already sent 100 g alert maps 1:1.
      uint8_t sent100 = 0;
      if (nvs_get_u8(lh, "warning100Sent", &sent100) == ESP_OK && sent100 != 0) {
        migration_.alert_flags = saveAlertMask(0x03) == ESP_OK;
      }
    }

    // Printer host (serial and access code lived in WifiConfig.h, not NVS)
    char host[64] = {};
    if (getString(lh, "mqttHost", host, sizeof(host)) == ESP_OK && host[0] != '\0') {
      auto cfg = std::make_unique<domain::DeviceConfig>();
      loadConfig(*cfg);
      if (domain::strEmpty(cfg->bambu.host) && domain::assignStr(cfg->bambu.host, host)) {
        migration_.mqtt_host = saveConfig(*cfg) == ESP_OK;
      }
    }

    // Recent print files: copied verbatim, parsed by bambu_client in F3
    size_t list_len = 0;
    if (nvs_get_str(lh, "filesList", nullptr, &list_len) == ESP_OK && list_len > 1) {
      auto list = std::make_unique<char[]>(list_len);
      size_t urls_len = 0;
      std::unique_ptr<char[]> urls;
      if (nvs_get_str(lh, "filesUrls", nullptr, &urls_len) == ESP_OK && urls_len > 1) {
        urls = std::make_unique<char[]>(urls_len);
        nvs_get_str(lh, "filesUrls", urls.get(), &urls_len);
      }
      Handle files(kNsFiles, NVS_READWRITE);
      if (files.err() == ESP_OK && nvs_get_str(lh, "filesList", list.get(), &list_len) == ESP_OK) {
        esp_err_t err = nvs_set_str(files.get(), kKeyFilesList, list.get());
        if (err == ESP_OK && urls) err = nvs_set_str(files.get(), kKeyFilesUrls, urls.get());
        if (err == ESP_OK) err = files.commit();
        migration_.files = err == ESP_OK;
      }
    }
  }

  Handle meta(kNsMeta, NVS_READWRITE);
  esp_err_t err = meta.err();
  if (err == ESP_OK) err = nvs_set_u8(meta.get(), kKeyMigrated, 1);
  if (err == ESP_OK) err = meta.commit();

  ESP_LOGI(kTag, "arduino migration: legacy=%d calib=%d spool=%d host=%d files=%d alerts=%d",
           migration_.legacy_found, migration_.calibration, migration_.spool, migration_.mqtt_host,
           migration_.files, migration_.alert_flags);
  return err;
}

}  // namespace fsense::platform
