#include "config_json/config_json.hpp"

#include <cstdio>
#include <cstring>

#include "cJSON.h"
#include "domain/config_keys.hpp"

namespace fsense::config_json {
namespace {

struct JsonPtr {
  explicit JsonPtr(cJSON* p) : ptr(p) {}
  ~JsonPtr() { cJSON_Delete(ptr); }
  JsonPtr(const JsonPtr&) = delete;
  JsonPtr& operator=(const JsonPtr&) = delete;
  cJSON* ptr;
};

void addBool(cJSON* o, const char* k, bool v) { cJSON_AddBoolToObject(o, k, v ? 1 : 0); }
void addHas(cJSON* o, const char* k, bool has) { addBool(o, k, has); }

const char* setLeaf(domain::DeviceConfig& c, const char* key, const cJSON* item, char* err, std::size_t cap) {
  char value[200];
  if (cJSON_IsString(item)) {
    std::snprintf(value, sizeof(value), "%s", item->valuestring);
  } else if (cJSON_IsBool(item)) {
    std::snprintf(value, sizeof(value), "%s", cJSON_IsTrue(item) ? "true" : "false");
  } else if (cJSON_IsNumber(item)) {
    std::snprintf(value, sizeof(value), "%.9g", item->valuedouble);
  } else {
    std::snprintf(err, cap, "%s: unsupported value type", key);
    return err;
  }
  if (const char* why = domain::setConfigValue(c, key, value); why != nullptr) {
    std::snprintf(err, cap, "%s: %s", key, why);
    return err;
  }
  return nullptr;
}

}  // namespace

std::size_t encode(const domain::DeviceConfig& c, char* buf, std::size_t cap) {
  JsonPtr root(cJSON_CreateObject());
  cJSON_AddNumberToObject(root.ptr, "v", domain::DeviceConfig::kSchemaVersion);

  cJSON* wifi = cJSON_AddObjectToObject(root.ptr, "wifi");
  cJSON_AddStringToObject(wifi, "ssid", c.wifi.ssid.data());
  addHas(wifi, "has_pass", !domain::strEmpty(c.wifi.pass));

  cJSON_AddStringToObject(root.ptr, "tz", c.tz.data());

  cJSON* tg = cJSON_AddObjectToObject(root.ptr, "telegram");
  addBool(tg, "enabled", c.telegram.enabled);
  addHas(tg, "has_token", !domain::strEmpty(c.telegram.token));
  cJSON_AddStringToObject(tg, "chat", c.telegram.chat.data());

  cJSON* bambu = cJSON_AddObjectToObject(root.ptr, "bambu");
  addBool(bambu, "enabled", c.bambu.enabled);
  cJSON_AddStringToObject(bambu, "host", c.bambu.host.data());
  cJSON_AddStringToObject(bambu, "serial", c.bambu.serial.data());
  addHas(bambu, "has_code", !domain::strEmpty(c.bambu.code));

  cJSON* alerts = cJSON_AddObjectToObject(root.ptr, "alerts");
  cJSON_AddNumberToObject(alerts, "warn", c.alerts.warn_g);
  cJSON_AddNumberToObject(alerts, "crit", c.alerts.crit_g);
  cJSON_AddNumberToObject(alerts, "hyst", c.alerts.hyst_g);
  cJSON_AddNumberToObject(alerts, "hum_warn", c.alerts.hum_warn_pct);
  cJSON_AddNumberToObject(alerts, "hum_crit", c.alerts.hum_crit_pct);

  cJSON* scale = cJSON_AddObjectToObject(root.ptr, "scale");
  cJSON_AddNumberToObject(scale, "stable_range_g", c.scale.stable_range_g);
  cJSON_AddNumberToObject(scale, "history_period_s", c.scale.history_period_s);
  cJSON_AddNumberToObject(scale, "core_min_g", c.scale.core_min_g);
  cJSON_AddNumberToObject(scale, "core_max_g", c.scale.core_max_g);
  cJSON_AddNumberToObject(scale, "net_tolerance_pct", c.scale.net_tolerance_pct);

  cJSON* printer = cJSON_AddObjectToObject(root.ptr, "printer");
  cJSON_AddNumberToObject(printer, "bed_step_c", c.printer.bed_step_c);
  cJSON_AddNumberToObject(printer, "bed_step_s", c.printer.bed_step_s);
  cJSON_AddNumberToObject(printer, "reprint_bed_c", c.printer.reprint_bed_c);
  cJSON_AddNumberToObject(printer, "load_temp_c", c.printer.load_temp_c);

  cJSON* cloud = cJSON_AddObjectToObject(root.ptr, "cloud");
  addBool(cloud, "enabled", c.cloud.enabled);
  cJSON_AddStringToObject(cloud, "uri", c.cloud.uri.data());
  cJSON_AddStringToObject(cloud, "user", c.cloud.user.data());
  addHas(cloud, "has_pass", !domain::strEmpty(c.cloud.pass));

  cJSON* ble = cJSON_AddObjectToObject(root.ptr, "ble");
  cJSON_AddStringToObject(ble, "name", c.ble.name.data());

  cJSON* bluetti = cJSON_AddObjectToObject(root.ptr, "bluetti");
  cJSON_AddBoolToObject(bluetti, "enabled", c.bluetti.enabled);
  cJSON_AddNumberToObject(bluetti, "poll_s", c.bluetti.poll_s);
  cJSON* power = cJSON_AddObjectToObject(root.ptr, "power");
  cJSON_AddNumberToObject(power, "capacity_wh", c.power.capacity_wh);
  cJSON_AddNumberToObject(power, "soc_warn", c.power.soc_warn);
  cJSON_AddNumberToObject(power, "soc_crit", c.power.soc_crit);
  cJSON_AddNumberToObject(power, "outage_delay_s", c.power.outage_delay_s);
  cJSON_AddNumberToObject(power, "pause_print_soc", c.power.pause_print_soc);

  if (cap == 0 || !cJSON_PrintPreallocated(root.ptr, buf, static_cast<int>(cap), false)) {
    if (cap > 0) buf[0] = '\0';
    return 0;
  }
  return std::strlen(buf);
}

const char* applyPatch(domain::DeviceConfig& c, const char* json, char* err, std::size_t cap) {
  JsonPtr root(cJSON_Parse(json != nullptr ? json : ""));
  if (!cJSON_IsObject(root.ptr)) {
    std::snprintf(err, cap, "patch: expected a JSON object");
    return err;
  }
  for (const cJSON* item = root.ptr->child; item != nullptr; item = item->next) {
    if (std::strcmp(item->string, "v") == 0) continue;
    if (cJSON_IsObject(item)) {
      for (const cJSON* leaf = item->child; leaf != nullptr; leaf = leaf->next) {
        if (std::strncmp(leaf->string, "has_", 4) == 0) continue;  // read-only flags
        char key[64];
        std::snprintf(key, sizeof(key), "%s.%s", item->string, leaf->string);
        if (setLeaf(c, key, leaf, err, cap) != nullptr) return err;
      }
    } else if (setLeaf(c, item->string, item, err, cap) != nullptr) {
      return err;
    }
  }
  return nullptr;
}

}  // namespace fsense::config_json
