#include <gtest/gtest.h>

#include <string>

#include "domain/config_model.hpp"

using namespace fsense::domain;

TEST(ConfigModel, DefaultsAreValidButIncomplete) {
  const DeviceConfig c = defaultConfig();
  EXPECT_EQ(validate(c), nullptr);
  EXPECT_FALSE(isComplete(c));
  EXPECT_STREQ(c.ble.name.data(), "FilamentSense");
  EXPECT_FLOAT_EQ(c.alerts.warn_g, 300.0F);
}

TEST(ConfigModel, CompleteWithWifi) {
  DeviceConfig c = defaultConfig();
  ASSERT_TRUE(assignStr(c.wifi.ssid, "home"));
  EXPECT_TRUE(isComplete(c));
}

TEST(ConfigModel, ValidationNamesTheField) {
  struct Case {
    void (*mutate)(DeviceConfig&);
    const char* field;
  };
  const Case cases[] = {
      {[](DeviceConfig& c) { c.alerts.crit_g = 400.0F; }, "alerts.crit_g"},
      {[](DeviceConfig& c) { c.alerts.warn_g = -1.0F; }, "alerts.warn_g"},
      {[](DeviceConfig& c) { c.alerts.hyst_g = 900.0F; }, "alerts.hyst_g"},
      {[](DeviceConfig& c) { c.alerts.hum_crit_pct = 30.0F; }, "alerts.hum_crit_pct"},
      {[](DeviceConfig& c) { c.alerts.hum_warn_pct = 120.0F; }, "alerts.hum_warn_pct"},
      {[](DeviceConfig& c) { c.scale.stable_range_g = 0.1F; }, "scale.stable_range_g"},
      {[](DeviceConfig& c) { c.scale.history_period_s = 10; }, "scale.history_period_s"},
      {[](DeviceConfig& c) { c.scale.core_min_g = 500.0F; }, "scale.core_min_g"},
      {[](DeviceConfig& c) { c.scale.net_tolerance_pct = 50.0F; }, "scale.net_tolerance_pct"},
      {[](DeviceConfig& c) { c.printer.bed_step_c = 0; }, "printer.bed_step_c"},
      {[](DeviceConfig& c) { c.printer.bed_step_s = 1; }, "printer.bed_step_s"},
      {[](DeviceConfig& c) { c.printer.reprint_bed_c = 200; }, "printer.reprint_bed_c"},
      {[](DeviceConfig& c) { c.printer.load_temp_c = 100; }, "printer.load_temp_c"},
      {[](DeviceConfig& c) { c.tz[0] = '\0'; }, "tz"},
      {[](DeviceConfig& c) { c.ble.name[0] = '\0'; }, "ble.name"},
      {[](DeviceConfig& c) { c.telegram.enabled = true; }, "telegram"},
      {[](DeviceConfig& c) { c.bambu.enabled = true; }, "bambu"},
      {[](DeviceConfig& c) { c.cloud.enabled = true; }, "cloud.uri"},
  };
  for (const Case& tc : cases) {
    DeviceConfig c = defaultConfig();
    tc.mutate(c);
    const char* err = validate(c);
    ASSERT_NE(err, nullptr) << tc.field;
    EXPECT_EQ(std::string(err).rfind(tc.field, 0), 0U) << err;
  }
}

TEST(ConfigModel, EnabledSectionsWithCredentialsAreValid) {
  DeviceConfig c = defaultConfig();
  c.telegram.enabled = true;
  assignStr(c.telegram.token, "123:abc");
  assignStr(c.telegram.chat, "42");
  c.bambu.enabled = true;
  assignStr(c.bambu.host, "192.168.0.103");
  assignStr(c.bambu.serial, "01P00A000000000");
  assignStr(c.bambu.code, "12345678");
  EXPECT_EQ(validate(c), nullptr);
}

TEST(ConfigModel, ChangedSubsystems) {
  const DeviceConfig a = defaultConfig();
  EXPECT_EQ(changedSubsystems(a, a), 0U);

  DeviceConfig b = a;
  assignStr(b.wifi.pass, "secret");
  b.alerts.warn_g = 250.0F;
  b.printer.load_temp_c = 230;
  EXPECT_EQ(changedSubsystems(a, b), kSubWifi | kSubAlerts | kSubPrinter);

  DeviceConfig c = a;
  assignStr(c.tz, "UTC0");
  c.telegram.enabled = true;
  c.bambu.enabled = true;
  c.cloud.enabled = true;
  assignStr(c.ble.name, "FS2");
  c.scale.history_period_s = 600;
  EXPECT_EQ(changedSubsystems(a, c),
            kSubTime | kSubTelegram | kSubBambu | kSubCloud | kSubBle | kSubScale);
}

TEST(FixedString, AssignRespectsCapacity) {
  FixedStr<4> s{};
  EXPECT_TRUE(assignStr(s, "abc"));
  EXPECT_FALSE(assignStr(s, "abcd"));
  EXPECT_STREQ(s.data(), "abc");
  EXPECT_FALSE(assignStr(s, nullptr));
}

TEST(ConfigModel, PowerAndBluettiValidation) {
  DeviceConfig c = defaultConfig();
  EXPECT_EQ(validate(c), nullptr);
  EXPECT_FALSE(c.bluetti.enabled);
  c.power.soc_crit = c.power.soc_warn;
  EXPECT_NE(validate(c), nullptr);
  c = defaultConfig();
  c.bluetti.poll_s = 5;
  EXPECT_NE(validate(c), nullptr);
  c = defaultConfig();
  c.power.pause_print_soc = 60;
  EXPECT_NE(validate(c), nullptr);
}

TEST(ConfigModel, PowerAndBluettiChangesAreSeparateSubsystems) {
  const DeviceConfig a = defaultConfig();
  DeviceConfig b = a;
  b.bluetti.enabled = true;
  EXPECT_EQ(changedSubsystems(a, b), kSubBluetti);
  b = a;
  b.power.soc_warn = 40;
  EXPECT_EQ(changedSubsystems(a, b), kSubPower);
}
