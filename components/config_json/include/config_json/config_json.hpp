#pragma once

// get_config / set_config payloads (contract v2 §8).

#include <cstddef>

#include "domain/config_model.hpp"

namespace fsense::config_json {

// Full config with secrets replaced by "has_*" flags. Returns length, 0 if it does not fit.
std::size_t encode(const domain::DeviceConfig& config, char* buf, std::size_t cap);

// Applies a patch such as {"wifi":{"ssid":"x","pass":"y"},"alerts":{"warn":250}} to config.
// Keys map to domain::setConfigValue ("wifi.ssid"); "v" and "has_*" are ignored.
// Returns nullptr on success, otherwise writes "<key>: <reason>" into err and returns err.
// The config may be partially modified on error - apply patches to a copy.
const char* applyPatch(domain::DeviceConfig& config, const char* json, char* err, std::size_t err_cap);

}  // namespace fsense::config_json
