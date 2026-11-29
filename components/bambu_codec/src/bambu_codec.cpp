#include "bambu_codec/bambu_codec.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "cJSON.h"

namespace fsense::bambu {
namespace {

struct JsonPtr {
  explicit JsonPtr(cJSON* p) : ptr(p) {}
  ~JsonPtr() { cJSON_Delete(ptr); }
  JsonPtr(const JsonPtr&) = delete;
  JsonPtr& operator=(const JsonPtr&) = delete;
  cJSON* ptr;
};

template <std::size_t N>
void readString(const cJSON* obj, const char* key, std::optional<domain::FixedStr<N>>& out) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (cJSON_IsString(item) && item->valuestring != nullptr) {
    domain::FixedStr<N> s{};
    std::snprintf(s.data(), N, "%s", item->valuestring);
    out = s;
  }
}

// Numbers sometimes arrive as strings ("254.9"); accept both.
bool readDouble(const cJSON* obj, const char* key, double& out) {
  const cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
  if (cJSON_IsNumber(item)) {
    out = item->valuedouble;
    return true;
  }
  if (cJSON_IsString(item) && item->valuestring != nullptr && item->valuestring[0] != '\0') {
    char* end = nullptr;
    out = std::strtod(item->valuestring, &end);
    return end != item->valuestring;
  }
  return false;
}

void readFloat(const cJSON* obj, const char* key, std::optional<float>& out) {
  double v = 0.0;
  if (readDouble(obj, key, v)) out = static_cast<float>(v);
}

void readInt(const cJSON* obj, const char* key, std::optional<int32_t>& out) {
  double v = 0.0;
  if (readDouble(obj, key, v)) out = static_cast<int32_t>(v);
}

std::size_t print(cJSON* root, char* buf, std::size_t cap) {
  if (root == nullptr || cap == 0) return 0;
  if (!cJSON_PrintPreallocated(root, buf, static_cast<int>(cap), false)) {
    buf[0] = '\0';
    return 0;
  }
  return std::strlen(buf);
}

cJSON* printEnvelope(cJSON* root, const char* sequence_id, const char* command) {
  cJSON* p = cJSON_AddObjectToObject(root, "print");
  cJSON_AddStringToObject(p, "sequence_id", sequence_id);
  cJSON_AddStringToObject(p, "command", command);
  return p;
}

bool endsWith(const char* s, const char* suffix) {
  const std::size_t n = std::strlen(s);
  const std::size_t m = std::strlen(suffix);
  return n > m && std::strcmp(s + n - m, suffix) == 0;
}

}  // namespace

bool parseReport(const char* json, std::size_t len, domain::BambuReport& out) {
  JsonPtr root(cJSON_ParseWithLength(json, len));
  const cJSON* p = cJSON_GetObjectItemCaseSensitive(root.ptr, "print");
  if (!cJSON_IsObject(p)) return false;

  out = domain::BambuReport{};
  readString(p, "gcode_state", out.gcode_state);
  readString(p, "gcode_file", out.gcode_file);
  readString(p, "subtask_name", out.subtask_name);
  readFloat(p, "nozzle_temper", out.nozzle_temp);
  readFloat(p, "nozzle_target_temper", out.nozzle_target);
  readFloat(p, "bed_temper", out.bed_temp);
  readFloat(p, "bed_target_temper", out.bed_target);
  readInt(p, "mc_percent", out.mc_percent);
  readInt(p, "mc_remaining_time", out.mc_remaining_min);
  readInt(p, "layer_num", out.layer_num);
  readInt(p, "total_layer_num", out.total_layers);
  readInt(p, "print_error", out.print_error);
  readInt(p, "hw_switch_state", out.hw_switch_state);
  readString(p, "command", out.command);
  readString(p, "result", out.result);
  readString(p, "sequence_id", out.sequence_id);
  readString(p, "param", out.param);
  readString(p, "url", out.url);
  return true;
}

std::size_t buildGcodeLine(char* buf, std::size_t cap, const char* gcode) {
  JsonPtr root(cJSON_CreateObject());
  cJSON* p = printEnvelope(root.ptr, "0", "gcode_line");
  cJSON_AddStringToObject(p, "param", gcode);
  cJSON_AddStringToObject(p, "user_id", "0");
  return print(root.ptr, buf, cap);
}

std::size_t buildPushall(char* buf, std::size_t cap) {
  JsonPtr root(cJSON_CreateObject());
  cJSON* p = cJSON_AddObjectToObject(root.ptr, "pushing");
  cJSON_AddStringToObject(p, "sequence_id", "0");
  cJSON_AddStringToObject(p, "command", "pushall");
  cJSON_AddNumberToObject(p, "version", 1);
  cJSON_AddNumberToObject(p, "push_target", 1);
  return print(root.ptr, buf, cap);
}

std::size_t buildPausePrint(char* buf, std::size_t cap) {
  JsonPtr root(cJSON_CreateObject());
  cJSON* p = cJSON_AddObjectToObject(root.ptr, "print");
  cJSON_AddStringToObject(p, "sequence_id", "0");
  cJSON_AddStringToObject(p, "command", "pause");
  return print(root.ptr, buf, cap);
}

std::size_t buildProjectFile(char* buf, std::size_t cap, const char* gcode_file, const char* learned_param,
                             const char* url_override) {
  if (gcode_file == nullptr || gcode_file[0] == '\0') return 0;

  // "W62245_sokil_plate_2.gcode" -> 3mf "W62245_sokil.3mf", param "Metadata/plate_2.gcode"
  char url_file[96];
  char derived_param[32] = {};
  std::snprintf(url_file, sizeof(url_file), "%s", gcode_file);
  if (endsWith(gcode_file, ".gcode")) {
    if (const char* pm = std::strstr(gcode_file, "_plate_"); pm != nullptr) {
      const int plate = std::atoi(pm + 7);
      if (plate > 0) {
        std::snprintf(url_file, sizeof(url_file), "%.*s.3mf", static_cast<int>(pm - gcode_file), gcode_file);
        std::snprintf(derived_param, sizeof(derived_param), "Metadata/plate_%d.gcode", plate);
      }
    }
  }
  const char* param = derived_param[0] != '\0'                              ? derived_param
                      : (learned_param != nullptr && learned_param[0] != '\0') ? learned_param
                                                                                : "Metadata/plate_1.gcode";
  int plate_idx = 0;
  if (const char* tag = std::strstr(param, "plate_"); tag != nullptr) {
    plate_idx = std::atoi(tag + 6) - 1;
    if (plate_idx < 0) plate_idx = 0;
  }
  char url[192];
  if (url_override != nullptr && url_override[0] != '\0') {
    std::snprintf(url, sizeof(url), "%s", url_override);
  } else {
    std::snprintf(url, sizeof(url), "file:///sdcard/cache/%s", url_file);
  }

  JsonPtr root(cJSON_CreateObject());
  cJSON* p = printEnvelope(root.ptr, domain::kOwnProjectFileSeq, "project_file");
  cJSON_AddStringToObject(p, "param", param);
  cJSON_AddStringToObject(p, "subtask_name", url_file);
  cJSON_AddNumberToObject(p, "plate_idx", plate_idx);
  cJSON_AddStringToObject(p, "url", url);
  cJSON_AddFalseToObject(p, "timelapse");
  cJSON_AddTrueToObject(p, "bed_leveling");
  cJSON_AddFalseToObject(p, "flow_cali");
  cJSON_AddFalseToObject(p, "vibration_cali");
  cJSON_AddFalseToObject(p, "layer_inspect");
  cJSON_AddFalseToObject(p, "use_ams");
  cJSON* mapping = cJSON_AddArrayToObject(p, "ams_mapping");
  cJSON_AddItemToArray(mapping, cJSON_CreateNumber(-1));
  return print(root.ptr, buf, cap);
}

std::size_t buildLoadFilament(char* buf, std::size_t cap, int current_nozzle_c, int target_c) {
  JsonPtr root(cJSON_CreateObject());
  cJSON* p = printEnvelope(root.ptr, "0", "ams_change_filament");
  cJSON_AddNumberToObject(p, "ams_id", 255);
  cJSON_AddNumberToObject(p, "slot_id", 0);
  cJSON_AddNumberToObject(p, "target", 254);
  cJSON_AddNumberToObject(p, "curr_temp", current_nozzle_c);
  cJSON_AddNumberToObject(p, "tar_temp", target_c);
  return print(root.ptr, buf, cap);
}

std::size_t buildUnloadFilament(char* buf, std::size_t cap) {
  JsonPtr root(cJSON_CreateObject());
  cJSON* p = printEnvelope(root.ptr, "0", "ams_change_filament");
  cJSON_AddNumberToObject(p, "ams_id", 255);
  cJSON_AddNumberToObject(p, "slot_id", 255);
  cJSON_AddNumberToObject(p, "target", 255);
  cJSON_AddNumberToObject(p, "curr_temp", 0);
  cJSON_AddNumberToObject(p, "tar_temp", 0);
  return print(root.ptr, buf, cap);
}

std::size_t encodeFileNames(const domain::RecentFiles& files, char* buf, std::size_t cap, std::size_t max_bytes) {
  const std::size_t limit = (max_bytes > 0 && max_bytes < cap) ? max_bytes : cap;
  // Drop the oldest entries until the array fits.
  for (std::size_t n = files.size() + 1; n-- > 0;) {
    JsonPtr arr(cJSON_CreateArray());
    for (std::size_t i = 0; i < n; ++i) cJSON_AddItemToArray(arr.ptr, cJSON_CreateString(files.name(i)));
    const std::size_t len = print(arr.ptr, buf, cap);
    if (len > 0 && len < limit) return len;
  }
  return 0;
}

std::size_t encodeFileUrls(const domain::RecentFiles& files, char* buf, std::size_t cap) {
  JsonPtr arr(cJSON_CreateArray());
  for (std::size_t i = 0; i < files.size(); ++i) cJSON_AddItemToArray(arr.ptr, cJSON_CreateString(files.url(i)));
  return print(arr.ptr, buf, cap);
}

void decodeFiles(const char* names_json, const char* urls_json, domain::RecentFiles& out) {
  out.clear();
  if (names_json == nullptr) return;
  JsonPtr names(cJSON_Parse(names_json));
  JsonPtr urls(urls_json != nullptr ? cJSON_Parse(urls_json) : nullptr);
  if (!cJSON_IsArray(names.ptr)) return;
  const int n = cJSON_GetArraySize(names.ptr);
  for (int i = 0; i < n; ++i) {
    const cJSON* name = cJSON_GetArrayItem(names.ptr, i);
    const cJSON* url = cJSON_IsArray(urls.ptr) ? cJSON_GetArrayItem(urls.ptr, i) : nullptr;
    if (!cJSON_IsString(name)) continue;
    out.append(name->valuestring, cJSON_IsString(url) ? url->valuestring : "");
  }
}

}  // namespace fsense::bambu
