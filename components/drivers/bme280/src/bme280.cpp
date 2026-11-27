#include "bme280/bme280.hpp"

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

namespace fsense::drivers {
namespace {

constexpr const char* kTag = "fs.bme280";
constexpr int kTimeoutMs = 50;
constexpr uint32_t kSclHz = 100000;

constexpr uint8_t kRegChipId = 0xD0;
constexpr uint8_t kRegReset = 0xE0;
constexpr uint8_t kRegCalibTP = 0x88;
constexpr uint8_t kRegCalibH = 0xE1;
constexpr uint8_t kRegCtrlHum = 0xF2;
constexpr uint8_t kRegStatus = 0xF3;
constexpr uint8_t kRegCtrlMeas = 0xF4;
constexpr uint8_t kRegConfig = 0xF5;
constexpr uint8_t kRegData = 0xF7;

constexpr uint8_t kChipIdBme280 = 0x60;
constexpr uint8_t kResetWord = 0xB6;
constexpr uint8_t kOversampleX1 = 0x01;
constexpr uint8_t kCtrlMeasSleep = (kOversampleX1 << 5) | (kOversampleX1 << 2) | 0x00;
constexpr uint8_t kCtrlMeasForced = (kOversampleX1 << 5) | (kOversampleX1 << 2) | 0x01;
constexpr uint8_t kStatusMeasuring = 0x08;
constexpr uint8_t kStatusImUpdate = 0x01;

}  // namespace

esp_err_t Bme280::readRegs(uint8_t reg, uint8_t* buf, size_t len) {
  return i2c_master_transmit_receive(static_cast<i2c_master_dev_handle_t>(dev_), &reg, 1, buf, len,
                                     kTimeoutMs);
}

esp_err_t Bme280::writeReg(uint8_t reg, uint8_t value) {
  const uint8_t frame[2] = {reg, value};
  return i2c_master_transmit(static_cast<i2c_master_dev_handle_t>(dev_), frame, sizeof(frame),
                             kTimeoutMs);
}

esp_err_t Bme280::init(gpio_num_t sda, gpio_num_t scl, uint8_t address) {
  i2c_master_bus_config_t bus_cfg{};
  bus_cfg.i2c_port = -1;
  bus_cfg.sda_io_num = sda;
  bus_cfg.scl_io_num = scl;
  bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
  bus_cfg.glitch_ignore_cnt = 7;
  bus_cfg.flags.enable_internal_pullup = 1;  // GY-BME280 boards also carry their own pull-ups
  i2c_master_bus_handle_t bus = nullptr;
  esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
  if (err != ESP_OK) {
    return err;
  }
  bus_ = bus;

  i2c_device_config_t dev_cfg{};
  dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dev_cfg.device_address = address;
  dev_cfg.scl_speed_hz = kSclHz;
  i2c_master_dev_handle_t dev = nullptr;
  err = i2c_master_bus_add_device(bus, &dev_cfg, &dev);
  if (err != ESP_OK) {
    return err;
  }
  dev_ = dev;

  uint8_t chip_id = 0;
  err = readRegs(kRegChipId, &chip_id, 1);
  if (err != ESP_OK || chip_id != kChipIdBme280) {
    ESP_LOGW(kTag, "not found at 0x%02x (err=%s, id=0x%02x)", address, esp_err_to_name(err), chip_id);
    i2c_master_bus_rm_device(dev);
    dev_ = nullptr;
    return err != ESP_OK ? err : ESP_ERR_NOT_FOUND;
  }

  err = writeReg(kRegReset, kResetWord);
  if (err != ESP_OK) return err;
  vTaskDelay(pdMS_TO_TICKS(5));
  uint8_t status = kStatusImUpdate;
  for (int i = 0; i < 10 && (status & kStatusImUpdate) != 0; ++i) {
    if (readRegs(kRegStatus, &status, 1) != ESP_OK) break;
    vTaskDelay(pdMS_TO_TICKS(2));
  }

  uint8_t tp[26];
  uint8_t h[7];
  err = readRegs(kRegCalibTP, tp, sizeof(tp));
  if (err == ESP_OK) err = readRegs(kRegCalibH, h, sizeof(h));
  if (err != ESP_OK) return err;
  cal_ = bme280::parseCalibration(tp, h);

  // ctrl_hum takes effect only after a ctrl_meas write.
  err = writeReg(kRegCtrlHum, kOversampleX1);
  if (err == ESP_OK) err = writeReg(kRegConfig, 0x00);
  if (err == ESP_OK) err = writeReg(kRegCtrlMeas, kCtrlMeasSleep);
  if (err == ESP_OK) ESP_LOGI(kTag, "ready at 0x%02x", address);
  return err;
}

esp_err_t Bme280::measure(Bme280Reading& out) {
  if (dev_ == nullptr) {
    return ESP_ERR_INVALID_STATE;
  }
  esp_err_t err = writeReg(kRegCtrlMeas, kCtrlMeasForced);
  if (err != ESP_OK) return err;

  vTaskDelay(pdMS_TO_TICKS(10));  // x1/x1/x1 conversion takes up to 9.3 ms
  uint8_t status = kStatusMeasuring;
  for (int i = 0; i < 10 && (status & kStatusMeasuring) != 0; ++i) {
    err = readRegs(kRegStatus, &status, 1);
    if (err != ESP_OK) return err;
    if ((status & kStatusMeasuring) != 0) vTaskDelay(pdMS_TO_TICKS(2));
  }
  if ((status & kStatusMeasuring) != 0) {
    return ESP_ERR_TIMEOUT;
  }

  uint8_t data[8];
  err = readRegs(kRegData, data, sizeof(data));
  if (err != ESP_OK) return err;
  const bme280::RawSample raw = bme280::parseRaw(data);
  if (raw.adc_t == bme280::kSkippedTP || raw.adc_p == bme280::kSkippedTP ||
      raw.adc_h == bme280::kSkippedH) {
    return ESP_ERR_INVALID_RESPONSE;
  }

  const bme280::Compensated c = bme280::compensate(cal_, raw);
  out.temp_c = static_cast<float>(c.temp_c_x100) / 100.0F;
  out.pressure_hpa = static_cast<float>(c.pressure_q24_8) / 256.0F / 100.0F;
  out.humidity_pct = static_cast<float>(c.humidity_q22_10) / 1024.0F;
  return ESP_OK;
}

}  // namespace fsense::drivers
