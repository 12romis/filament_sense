#include "domain/config_keys.hpp"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace fsense::domain {
namespace {

enum class Kind : uint8_t { kStr, kBool, kFloat, kU16, kI16 };

struct Key {
  const char* name;
  Kind kind;
  bool secret;
  void* (*field)(DeviceConfig&);
  std::size_t capacity;  // for strings
};

#define FS_STR(name, member, secret) \
  {name, Kind::kStr, secret, [](DeviceConfig& c) -> void* { return c.member.data(); }, sizeof(DeviceConfig{}.member)}
#define FS_NUM(name, kind, member) \
  {name, kind, false, [](DeviceConfig& c) -> void* { return &c.member; }, 0}

const Key kKeys[] = {
    FS_STR("wifi.ssid", wifi.ssid, false),
    FS_STR("wifi.pass", wifi.pass, true),
    FS_STR("tz", tz, false),
    FS_NUM("telegram.enabled", Kind::kBool, telegram.enabled),
    FS_STR("telegram.token", telegram.token, true),
    FS_STR("telegram.chat", telegram.chat, false),
    FS_NUM("bambu.enabled", Kind::kBool, bambu.enabled),
    FS_STR("bambu.host", bambu.host, false),
    FS_STR("bambu.serial", bambu.serial, false),
    FS_STR("bambu.code", bambu.code, true),
    FS_NUM("alerts.warn", Kind::kFloat, alerts.warn_g),
    FS_NUM("alerts.crit", Kind::kFloat, alerts.crit_g),
    FS_NUM("alerts.hyst", Kind::kFloat, alerts.hyst_g),
    FS_NUM("alerts.hum_warn", Kind::kFloat, alerts.hum_warn_pct),
    FS_NUM("alerts.hum_crit", Kind::kFloat, alerts.hum_crit_pct),
    FS_NUM("scale.stable_range_g", Kind::kFloat, scale.stable_range_g),
    FS_NUM("scale.history_period_s", Kind::kU16, scale.history_period_s),
    FS_NUM("scale.core_min_g", Kind::kFloat, scale.core_min_g),
    FS_NUM("scale.core_max_g", Kind::kFloat, scale.core_max_g),
    FS_NUM("scale.net_tolerance_pct", Kind::kFloat, scale.net_tolerance_pct),
    FS_NUM("printer.bed_step_c", Kind::kI16, printer.bed_step_c),
    FS_NUM("printer.bed_step_s", Kind::kI16, printer.bed_step_s),
    FS_NUM("printer.reprint_bed_c", Kind::kI16, printer.reprint_bed_c),
    FS_NUM("printer.load_temp_c", Kind::kI16, printer.load_temp_c),
    FS_NUM("cloud.enabled", Kind::kBool, cloud.enabled),
    FS_STR("cloud.uri", cloud.uri, false),
    FS_STR("cloud.user", cloud.user, false),
    FS_STR("cloud.pass", cloud.pass, true),
    FS_STR("ble.name", ble.name, false),
    FS_NUM("bluetti.enabled", Kind::kBool, bluetti.enabled),
    FS_NUM("bluetti.poll_s", Kind::kU16, bluetti.poll_s),
    FS_NUM("power.capacity_wh", Kind::kU16, power.capacity_wh),
    FS_NUM("power.soc_warn", Kind::kU16, power.soc_warn),
    FS_NUM("power.soc_crit", Kind::kU16, power.soc_crit),
    FS_NUM("power.outage_delay_s", Kind::kU16, power.outage_delay_s),
    FS_NUM("power.pause_print_soc", Kind::kU16, power.pause_print_soc),
};

#undef FS_STR
#undef FS_NUM

const Key* find(const char* name) {
  if (name == nullptr) return nullptr;
  for (const Key& k : kKeys) {
    if (std::strcmp(k.name, name) == 0) return &k;
  }
  return nullptr;
}

bool parseBool(const char* v, bool& out) {
  const char* truthy[] = {"1", "true", "on", "yes"};
  const char* falsy[] = {"0", "false", "off", "no"};
  for (const char* t : truthy) if (std::strcmp(v, t) == 0) { out = true; return true; }
  for (const char* f : falsy) if (std::strcmp(v, f) == 0) { out = false; return true; }
  return false;
}

bool parseNumber(const char* v, double& out) {
  if (v[0] == '\0') return false;
  char* end = nullptr;
  errno = 0;
  out = std::strtod(v, &end);
  return errno == 0 && end != v && *end == '\0' && std::isfinite(out);
}

}  // namespace

const char* setConfigValue(DeviceConfig& config, const char* key, const char* value) {
  const Key* k = find(key);
  if (k == nullptr) return "unknown key";
  if (value == nullptr) return "missing value";
  void* field = k->field(config);

  switch (k->kind) {
    case Kind::kStr: {
      const std::size_t len = std::strlen(value);
      if (len >= k->capacity) return "value too long";
      std::memcpy(field, value, len + 1);
      return nullptr;
    }
    case Kind::kBool: {
      bool b = false;
      if (!parseBool(value, b)) return "expected true/false";
      *static_cast<bool*>(field) = b;
      return nullptr;
    }
    case Kind::kFloat: {
      double d = 0.0;
      if (!parseNumber(value, d)) return "expected a number";
      *static_cast<float*>(field) = static_cast<float>(d);
      return nullptr;
    }
    case Kind::kU16: {
      double d = 0.0;
      if (!parseNumber(value, d) || d < 0 || d > 65535 || d != std::floor(d)) return "expected an integer 0..65535";
      *static_cast<uint16_t*>(field) = static_cast<uint16_t>(d);
      return nullptr;
    }
    case Kind::kI16: {
      double d = 0.0;
      if (!parseNumber(value, d) || d < -32768 || d > 32767 || d != std::floor(d)) return "expected an integer";
      *static_cast<int16_t*>(field) = static_cast<int16_t>(d);
      return nullptr;
    }
  }
  return "unsupported";
}

bool isSecretKey(const char* key) {
  const Key* k = find(key);
  return k != nullptr && k->secret;
}

std::size_t configKeyCount() { return sizeof(kKeys) / sizeof(kKeys[0]); }

const char* configKeyName(std::size_t index) {
  return index < configKeyCount() ? kKeys[index].name : nullptr;
}

}  // namespace fsense::domain
