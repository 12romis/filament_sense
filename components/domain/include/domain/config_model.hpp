#pragma once

// Device configuration model (ADR 0008, contract v2 §8). Trivially copyable so that
// config_store can persist it as one NVS blob; JSON mapping lives in the services layer.

#include <cstdint>
#include <type_traits>

#include "domain/fixed_string.hpp"

namespace fsense::domain {

struct WifiSection {
  FixedStr<33> ssid{};
  FixedStr<65> pass{};
};

struct TelegramSection {
  bool enabled = false;
  FixedStr<80> token{};
  FixedStr<24> chat{};
};

struct BambuSection {
  bool enabled = false;
  FixedStr<64> host{};
  FixedStr<24> serial{};
  FixedStr<16> code{};
};

struct AlertsSection {
  float warn_g = 300.0F;
  float crit_g = 100.0F;
  float hyst_g = 20.0F;
  float hum_warn_pct = 40.0F;
  float hum_crit_pct = 50.0F;
};

struct ScaleSection {
  float stable_range_g = 2.0F;
  uint16_t history_period_s = 300;
  float core_min_g = 80.0F;
  float core_max_g = 450.0F;
  float net_tolerance_pct = 3.0F;
};

struct PrinterSection {
  int16_t bed_step_c = 9;
  int16_t bed_step_s = 15;
  int16_t reprint_bed_c = 55;
  int16_t load_temp_c = 220;
};

struct CloudSection {
  bool enabled = false;
  FixedStr<128> uri{};
  FixedStr<32> user{};
  FixedStr<64> pass{};
};

struct BleSection {
  FixedStr<21> name{};
};

struct DeviceConfig {
  static constexpr uint8_t kSchemaVersion = 1;

  WifiSection wifi;
  FixedStr<48> tz{};
  TelegramSection telegram;
  BambuSection bambu;
  AlertsSection alerts;
  ScaleSection scale;
  PrinterSection printer;
  CloudSection cloud;
  BleSection ble;
};

static_assert(std::is_trivially_copyable_v<DeviceConfig>, "persisted as an NVS blob");

DeviceConfig defaultConfig();

// nullptr when valid, otherwise a static message naming the field ("alerts.crit_g ...").
const char* validate(const DeviceConfig& config);

// Wi-Fi is the only mandatory part: without it the device works over BLE only.
bool isComplete(const DeviceConfig& config);

enum Subsystem : uint32_t {
  kSubWifi = 1U << 0,
  kSubTime = 1U << 1,
  kSubTelegram = 1U << 2,
  kSubBambu = 1U << 3,
  kSubCloud = 1U << 4,
  kSubBle = 1U << 5,
  kSubAlerts = 1U << 6,
  kSubScale = 1U << 7,
  kSubPrinter = 1U << 8,
};

// Bitmask of Subsystem values whose settings differ; used to restart only what changed.
uint32_t changedSubsystems(const DeviceConfig& before, const DeviceConfig& after);

}  // namespace fsense::domain
