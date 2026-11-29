// Composition root (ADR 0004): creates services and starts tasks.
// F5: NVS + migration, history journal, sensors, app_core, Wi-Fi, SNTP, Telegram, Bambu MQTT, BLE v2, console.

#include <cinttypes>

#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "app_core/app_core.hpp"
#include "bambu_client/bambu_client.hpp"
#include "ble_gateway/ble_gateway.hpp"
#include "bluetti_client/bluetti_client.hpp"
#include "config_store/config_store.hpp"
#include "dev_console/dev_console.hpp"
#include "domain/config_model.hpp"
#include "hardware_config.hpp"
#include "history_log/history_log.hpp"
#include "protocol/state_codec.hpp"
#include "notifier/notifier.hpp"
#include "sensor_service/sensor_service.hpp"
#include "time_service/time_service.hpp"
#include "wifi_manager/wifi_manager.hpp"

namespace {

constexpr const char* kTag = "fs.main";

// Long-lived services: static storage, never destroyed (ADR 0002).
fsense::platform::ConfigStore g_store;
fsense::services::SensorService g_sensors;
fsense::services::DevConsole g_console;
fsense::services::AppCore g_app;
fsense::services::Notifier g_notifier;
fsense::services::BambuClient g_bambu;
fsense::platform::WifiManager g_wifi;
fsense::platform::TimeService g_time;
fsense::services::BleGateway g_ble;
fsense::services::BluettiClient g_bluetti;
fsense::platform::HistoryLog g_history;

// Button 1 long press opens the BLE pairing window; everything else belongs to app_core.
void onButton(std::size_t index, fsense::drivers::ButtonEvent event, void* ctx) {
  if (index == 0 && event == fsense::drivers::ButtonEvent::kLongPress) {
    g_ble.openPairingWindow();
    return;
  }
  fsense::services::AppCore::onButton(index, event, ctx);
}
fsense::domain::DeviceConfig g_config;

const char* resetReasonName(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON:  return "poweron";
    case ESP_RST_SW:       return "software";
    case ESP_RST_PANIC:    return "panic";
    case ESP_RST_INT_WDT:  return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT:      return "wdt";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_DEEPSLEEP:return "deepsleep";
    case ESP_RST_USB:      return "usb";
    default:               return "other";
  }
}

esp_err_t initNvs() {
  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    // Only happens after a partition layout change; config is re-provisioned from the app.
    ESP_LOGW(kTag, "nvs: erasing (%s)", esp_err_to_name(err));
    ESP_ERROR_CHECK(nvs_flash_erase());
    err = nvs_flash_init();
  }
  return err;
}

void logBanner() {
  const esp_app_desc_t* app = esp_app_get_description();
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  uint32_t flash_size = 0;
  esp_flash_get_size(nullptr, &flash_size);

  ESP_LOGI(kTag, "FilamentSense %s (IDF %s)", app->version, esp_get_idf_version());
  ESP_LOGI(kTag, "chip rev %u.%u, flash %" PRIu32 " MB, reset=%s", chip.revision / 100,
           chip.revision % 100, flash_size / (1024 * 1024), resetReasonName(esp_reset_reason()));
  ESP_LOGI(kTag, "heap free=%u min=%u", static_cast<unsigned>(esp_get_free_heap_size()),
           static_cast<unsigned>(esp_get_minimum_free_heap_size()));
  ESP_LOGI(kTag, "BLE contract v2, STATE packet %u bytes",
           static_cast<unsigned>(fsense::protocol::kStateSize));
}

}  // namespace

extern "C" void app_main(void) {
  ESP_ERROR_CHECK(initNvs());
  logBanner();

  ESP_ERROR_CHECK(g_store.init());
  if (g_history.init() != ESP_OK) ESP_LOGE(kTag, "history journal unavailable, continuing without it");
  g_store.loadConfig(g_config);

  fsense::domain::Calibration calibration;
  if (g_store.loadCalibration(calibration) != ESP_OK) {
    ESP_LOGW(kTag, "scale not calibrated: use 'calib zero' and 'calib known <g>'");
  }

  fsense::services::SensorPins pins;
  pins.hx711_dout = fsense::hw::kHx711Dout;
  pins.hx711_sck = fsense::hw::kHx711Sck;
  pins.i2c_sda = fsense::hw::kI2cSda;
  pins.i2c_scl = fsense::hw::kI2cScl;
  pins.bme280_address = fsense::hw::kBme280Address;
  pins.buttons = {fsense::hw::kButton1, fsense::hw::kButton2};
  pins.button_count = 2;
  pins.led = fsense::hw::kStatusLed;

  fsense::domain::ScaleFilterConfig filter;
  filter.stable_range_g = g_config.scale.stable_range_g;
  ESP_ERROR_CHECK(g_sensors.start(pins, calibration, filter));

  ESP_ERROR_CHECK(g_wifi.init(&fsense::services::AppCore::onWifiLink, &g_app));
  ESP_ERROR_CHECK(g_time.start(g_config.tz.data()));
  ESP_ERROR_CHECK(g_notifier.start(g_config.telegram));
  g_bambu.setCallbacks(&fsense::services::AppCore::onBambuReport, &fsense::services::AppCore::onBambuLink, &g_app);

  fsense::services::AppCore::Deps deps;
  deps.store = &g_store;
  deps.sensors = &g_sensors;
  deps.notifier = &g_notifier;
  deps.bambu = &g_bambu;
  deps.bluetti = &g_bluetti;
  deps.wifi = &g_wifi;
  deps.time = &g_time;
  deps.history = &g_history;
  fsense::services::AppCore::Sinks sinks;
  sinks.on_state = &fsense::services::BleGateway::onState;
  sinks.on_printer = &fsense::services::BleGateway::onPrinter;
  sinks.on_event = &fsense::services::BleGateway::onEvent;
  sinks.on_power = &fsense::services::BleGateway::onPower;
  sinks.ctx = &g_ble;
  g_app.setSinks(sinks);
  ESP_ERROR_CHECK(g_app.start(deps, g_config));
  g_sensors.setEventCallbacks(&fsense::services::AppCore::onStableWeight, &fsense::services::AppCore::onEnv, &g_app);
  g_sensors.setButtonCallback(&onButton, &g_app);

  fsense::services::BleGateway::Deps ble_deps;
  ble_deps.app = &g_app;
  ble_deps.sensors = &g_sensors;
  ble_deps.wifi = &g_wifi;
  ble_deps.history = &g_history;
  ESP_ERROR_CHECK(g_ble.start(ble_deps, g_config.ble.name.data()));
  // F8: after NimBLE (the task calls into it); app_core has already applied bluetti.enabled.
  ESP_ERROR_CHECK(g_bluetti.start(&fsense::services::AppCore::onPowerReading, &g_app));

  if (!fsense::domain::isComplete(g_config)) {
    ESP_LOGW(kTag, "Wi-Fi not configured: cfg set wifi.ssid <name>, cfg set wifi.pass <password>");
  }
  ESP_ERROR_CHECK(g_wifi.apply(g_config.wifi));
  ESP_ERROR_CHECK(g_bambu.apply(g_config.bambu));
  g_console.setBluetti(&g_bluetti);
  ESP_ERROR_CHECK(g_console.start(g_store, g_sensors, g_app));
}
