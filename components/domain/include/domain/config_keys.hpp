#pragma once

// Dotted-key access to DeviceConfig, names as in BLE contract v2 §8 ("alerts.warn", "wifi.pass").
// Used by the console ("cfg set") and, in F4, by the BLE set_config patch.

#include <cstddef>

#include "domain/config_model.hpp"

namespace fsense::domain {

// Sets one value from text. Returns nullptr on success or a static error message.
// Does not run validate(): the caller checks the whole config after all changes.
const char* setConfigValue(DeviceConfig& config, const char* key, const char* value);

// True for keys that are never echoed back (contract: write-only secrets).
bool isSecretKey(const char* key);

std::size_t configKeyCount();
const char* configKeyName(std::size_t index);

}  // namespace fsense::domain
