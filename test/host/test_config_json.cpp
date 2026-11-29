#include <gtest/gtest.h>

#include <string>

#include "cJSON.h"
#include "config_json/config_json.hpp"

using namespace fsense;

TEST(ConfigJson, EncodeMasksSecrets) {
  domain::DeviceConfig c = domain::defaultConfig();
  domain::assignStr(c.wifi.ssid, "home");
  domain::assignStr(c.wifi.pass, "secret-pass");
  domain::assignStr(c.telegram.token, "123:tok");
  char buf[1024];
  ASSERT_GT(config_json::encode(c, buf, sizeof(buf)), 0U);
  const std::string j = buf;
  EXPECT_EQ(j.find("secret-pass"), std::string::npos);
  EXPECT_EQ(j.find("123:tok"), std::string::npos);
  EXPECT_NE(j.find("\"has_pass\":true"), std::string::npos);
  EXPECT_NE(j.find("\"has_token\":true"), std::string::npos);
  EXPECT_NE(j.find("\"ssid\":\"home\""), std::string::npos);
  EXPECT_NE(j.find("\"reprint_bed_c\":55"), std::string::npos);
  EXPECT_LT(j.size(), 1000U);
  EXPECT_EQ(config_json::encode(c, buf, 16), 0U);
}

TEST(ConfigJson, PatchAppliesNestedKeys) {
  domain::DeviceConfig c = domain::defaultConfig();
  char err[96];
  const char* patch =
      R"({"v":1,"wifi":{"ssid":"lab","pass":"p","has_pass":false},"tz":"UTC0",)"
      R"("alerts":{"warn":250,"crit":80},"telegram":{"enabled":false},"printer":{"reprint_bed_c":60}})";
  ASSERT_EQ(config_json::applyPatch(c, patch, err, sizeof(err)), nullptr) << err;
  EXPECT_STREQ(c.wifi.ssid.data(), "lab");
  EXPECT_STREQ(c.wifi.pass.data(), "p");
  EXPECT_STREQ(c.tz.data(), "UTC0");
  EXPECT_FLOAT_EQ(c.alerts.warn_g, 250.0F);
  EXPECT_EQ(c.printer.reprint_bed_c, 60);
  EXPECT_EQ(domain::validate(c), nullptr);
}

TEST(ConfigJson, PatchErrorsNameTheKey) {
  domain::DeviceConfig c = domain::defaultConfig();
  char err[96];
  EXPECT_NE(config_json::applyPatch(c, "[1]", err, sizeof(err)), nullptr);
  EXPECT_NE(config_json::applyPatch(c, R"({"wifi":{"bogus":1}})", err, sizeof(err)), nullptr);
  EXPECT_STREQ(err, "wifi.bogus: unknown key");
  EXPECT_NE(config_json::applyPatch(c, R"({"alerts":{"warn":null}})", err, sizeof(err)), nullptr);
  EXPECT_STREQ(err, "alerts.warn: unsupported value type");
  EXPECT_NE(config_json::applyPatch(c, R"({"printer":{"bed_step_c":2.5}})", err, sizeof(err)), nullptr);
}

TEST(ConfigJson, RoundTripNonSecretFields) {
  domain::DeviceConfig a = domain::defaultConfig();
  a.alerts.hum_warn_pct = 42.5F;
  a.scale.history_period_s = 600;
  domain::assignStr(a.bambu.host, "192.168.0.103");
  char buf[1024];
  config_json::encode(a, buf, sizeof(buf));
  domain::DeviceConfig b = domain::defaultConfig();
  char err[96];
  ASSERT_EQ(config_json::applyPatch(b, buf, err, sizeof(err)), nullptr) << err;
  EXPECT_EQ(domain::changedSubsystems(a, b), 0U);
}

TEST(ConfigJson, PatchesStationSettings) {
  domain::DeviceConfig c = domain::defaultConfig();
  char err[96];
  ASSERT_EQ(config_json::applyPatch(c, R"({"bluetti":{"enabled":true,"poll_s":30},"power":{"soc_warn":40}})", err,
                                    sizeof(err)),
            nullptr)
      << err;
  EXPECT_TRUE(c.bluetti.enabled);
  EXPECT_EQ(c.bluetti.poll_s, 30);
  EXPECT_EQ(c.power.soc_warn, 40);
  char json[2048];
  ASSERT_GT(config_json::encode(c, json, sizeof(json)), 0U);
  EXPECT_NE(std::string(json).find("\"bluetti\":{\"enabled\":true,\"poll_s\":30}"), std::string::npos) << json;
}
