#include <gtest/gtest.h>

#include <string>

#include "domain/config_keys.hpp"

using namespace fsense::domain;

TEST(ConfigKeys, SetsEachKind) {
  DeviceConfig c = defaultConfig();
  EXPECT_EQ(setConfigValue(c, "wifi.ssid", "home"), nullptr);
  EXPECT_STREQ(c.wifi.ssid.data(), "home");
  EXPECT_EQ(setConfigValue(c, "telegram.enabled", "on"), nullptr);
  EXPECT_TRUE(c.telegram.enabled);
  EXPECT_EQ(setConfigValue(c, "telegram.enabled", "0"), nullptr);
  EXPECT_FALSE(c.telegram.enabled);
  EXPECT_EQ(setConfigValue(c, "alerts.warn", "250.5"), nullptr);
  EXPECT_FLOAT_EQ(c.alerts.warn_g, 250.5F);
  EXPECT_EQ(setConfigValue(c, "scale.history_period_s", "600"), nullptr);
  EXPECT_EQ(c.scale.history_period_s, 600);
  EXPECT_EQ(setConfigValue(c, "printer.load_temp_c", "230"), nullptr);
  EXPECT_EQ(c.printer.load_temp_c, 230);
  EXPECT_EQ(validate(c), nullptr);
}

TEST(ConfigKeys, RejectsBadInput) {
  DeviceConfig c = defaultConfig();
  EXPECT_STREQ(setConfigValue(c, "nope", "1"), "unknown key");
  EXPECT_STREQ(setConfigValue(c, "wifi.ssid", nullptr), "missing value");
  EXPECT_STREQ(setConfigValue(c, "bambu.enabled", "maybe"), "expected true/false");
  EXPECT_STREQ(setConfigValue(c, "alerts.warn", "abc"), "expected a number");
  EXPECT_STREQ(setConfigValue(c, "alerts.warn", ""), "expected a number");
  EXPECT_NE(setConfigValue(c, "scale.history_period_s", "-1"), nullptr);
  EXPECT_NE(setConfigValue(c, "scale.history_period_s", "1.5"), nullptr);
  EXPECT_NE(setConfigValue(c, "printer.bed_step_c", "99999"), nullptr);
  EXPECT_STREQ(setConfigValue(c, "bambu.code", std::string(40, 'x').c_str()), "value too long");
}

TEST(ConfigKeys, SecretsAndListing) {
  EXPECT_TRUE(isSecretKey("wifi.pass"));
  EXPECT_TRUE(isSecretKey("telegram.token"));
  EXPECT_FALSE(isSecretKey("wifi.ssid"));
  EXPECT_FALSE(isSecretKey("unknown"));
  ASSERT_GT(configKeyCount(), 20U);
  EXPECT_STREQ(configKeyName(0), "wifi.ssid");
  EXPECT_EQ(configKeyName(configKeyCount()), nullptr);
}

TEST(ConfigKeys, EveryKeyAcceptsAValue) {
  // "1" is a valid string, bool and number, so every key must accept it.
  for (std::size_t i = 0; i < configKeyCount(); ++i) {
    DeviceConfig c = defaultConfig();
    EXPECT_EQ(setConfigValue(c, configKeyName(i), "1"), nullptr) << configKeyName(i);
  }
}
