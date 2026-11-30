#include <gtest/gtest.h>

#include "domain/power_policy.hpp"

using namespace fsense::domain;

namespace {

PowerReading grid(uint8_t soc, uint16_t out_w = 50) {
  PowerReading r;
  r.soc = soc;
  r.grid_v_x10 = 2110;
  r.ac_in_w = 300;
  r.ac_out_w = out_w;
  return r;
}

PowerReading battery(uint8_t soc, uint16_t out_w = 128) {
  PowerReading r;
  r.soc = soc;
  r.grid_v_x10 = 17;  // noise without grid, as seen on the AC50P
  r.ac_out_w = out_w;
  return r;
}

}  // namespace

TEST(PowerPolicy, OutageNeedsDelayThenEndsWithDurationAndUsage) {
  PowerPolicy p;
  uint32_t t = 0;
  EXPECT_FALSE(p.onReading(grid(80), t).has_value());
  t += 60000;
  EXPECT_FALSE(p.onReading(battery(80), t).has_value());  // grid just dropped
  t += 30000;
  EXPECT_FALSE(p.onReading(battery(80), t).has_value());  // 30 s < 60 s
  t += 30000;
  auto ev = p.onReading(battery(79), t);
  ASSERT_TRUE(ev.has_value());
  EXPECT_EQ(ev->type, PowerEventType::kOutageStarted);
  EXPECT_EQ(ev->soc, 79);
  EXPECT_GT(ev->runtime_min, 0U);
  EXPECT_TRUE(p.onBattery());

  t += 3600000;
  EXPECT_FALSE(p.onReading(grid(55), t).has_value());  // grid back, not yet 30 s
  t += 30000;
  ev = p.onReading(grid(56), t);
  ASSERT_TRUE(ev.has_value());
  EXPECT_EQ(ev->type, PowerEventType::kOutageEnded);
  EXPECT_EQ(ev->duration_s, 3660U);  // from the drop to the return
  EXPECT_EQ(ev->soc_used, 24);  // counted from 80 % when the grid went, not 79 % at the announcement
  EXPECT_FALSE(p.onBattery());
}

TEST(PowerPolicy, ShortBlipIsNotAnOutage) {
  PowerPolicy p;
  p.onReading(grid(80), 0);
  p.onReading(battery(80), 10000);
  EXPECT_FALSE(p.onReading(grid(80), 40000).has_value());
  EXPECT_FALSE(p.onReading(grid(80), 200000).has_value());
  EXPECT_FALSE(p.onBattery());
}

TEST(PowerPolicy, LevelsOncePerOutage) {
  PowerPolicyConfig cfg;
  cfg.outage_delay_ms = 0;
  PowerPolicy p(cfg);
  uint32_t t = 0;
  p.onReading(grid(40), t);
  ASSERT_EQ(p.onReading(battery(40), t += 1000)->type, PowerEventType::kOutageStarted);
  EXPECT_FALSE(p.onReading(battery(31), t += 60000).has_value());
  EXPECT_EQ(p.onReading(battery(30), t += 60000)->type, PowerEventType::kSocWarn);
  EXPECT_FALSE(p.onReading(battery(29), t += 60000).has_value());
  EXPECT_FALSE(p.onReading(battery(30), t += 60000).has_value());
  EXPECT_EQ(p.onReading(battery(15), t += 60000)->type, PowerEventType::kSocCrit);
  EXPECT_FALSE(p.onReading(battery(14), t += 60000).has_value());
}

TEST(PowerPolicy, OutageStartingLowSkipsWarn) {
  PowerPolicyConfig cfg;
  cfg.outage_delay_ms = 0;
  PowerPolicy p(cfg);
  p.onReading(grid(25), 0);
  ASSERT_EQ(p.onReading(battery(25), 1000)->type, PowerEventType::kOutageStarted);
  EXPECT_FALSE(p.onReading(battery(24), 61000).has_value());
  EXPECT_EQ(p.onReading(battery(15), 121000)->type, PowerEventType::kSocCrit);
}

TEST(PowerPolicy, BootingOnBatteryIsAnOutageWithoutStartEvent) {
  PowerPolicy p;
  EXPECT_FALSE(p.onReading(battery(70), 0).has_value());
  EXPECT_TRUE(p.onBattery());
  EXPECT_FALSE(p.onReading(grid(70), 1000).has_value());
  EXPECT_EQ(p.onReading(grid(70), 31000)->type, PowerEventType::kOutageEnded);
}

TEST(PowerPolicy, FullyChargedOnceUntilBelow95) {
  PowerPolicy p;
  p.onReading(grid(98), 0);
  EXPECT_EQ(p.onReading(grid(100), 60000)->type, PowerEventType::kFullyCharged);
  EXPECT_FALSE(p.onReading(grid(100), 120000).has_value());
  EXPECT_FALSE(p.onReading(grid(96), 180000).has_value());
  EXPECT_FALSE(p.onReading(grid(100), 240000).has_value());
  p.onReading(grid(94), 300000);
  EXPECT_EQ(p.onReading(grid(100), 360000)->type, PowerEventType::kFullyCharged);
}

TEST(PowerPolicy, LinkLostOnceAndRestored) {
  PowerPolicy p;
  p.onReading(grid(60), 0);
  EXPECT_FALSE(p.onTick(599000).has_value());
  auto ev = p.onTick(600000);
  ASSERT_TRUE(ev.has_value());
  EXPECT_EQ(ev->type, PowerEventType::kLinkLost);
  EXPECT_EQ(ev->duration_s, 600U);
  EXPECT_FALSE(p.onTick(900000).has_value());
  EXPECT_EQ(p.onReading(grid(60), 910000)->type, PowerEventType::kLinkRestored);
}

TEST(PowerPolicy, RuntimeFromSmoothedLoad) {
  PowerPolicy p;  // 512 Wh
  p.onReading(battery(50, 128), 0);
  EXPECT_EQ(p.runtimeMinutes(), 120U);  // 256 Wh / 128 W = 2 h
  p.onReading(battery(50, 0), 60000);  // a sudden drop moves the average only partly
  EXPECT_GT(p.runtimeMinutes(), 120U);
  EXPECT_LT(p.runtimeMinutes(), 1000U);
}

TEST(PowerReading, GridAndCharging) {
  PowerReading r;
  r.grid_v_x10 = 2113;
  EXPECT_TRUE(r.gridPresent());
  r.grid_v_x10 = 19;
  EXPECT_FALSE(r.gridPresent());
  r.ac_in_w = 316;
  r.ac_out_w = 11;
  EXPECT_TRUE(r.gridPresent());
  EXPECT_TRUE(r.charging());
}

TEST(PowerPolicy, AlreadyFullAtStartIsNotAnnounced) {
  PowerPolicy p;
  EXPECT_FALSE(p.onReading(grid(100), 0).has_value());
  EXPECT_FALSE(p.onReading(grid(100), 60000).has_value());
}

TEST(PowerPolicy, RuntimeFromChargeDropWhenNoLoadIsReported) {
  PowerPolicy p;
  uint32_t t = 0;
  p.onReading(grid(100, 0), t);
  p.onReading(battery(100, 0), t += 60000);
  p.onReading(battery(99, 0), t += 300000);  // first step only anchors: it began mid-percent
  EXPECT_EQ(p.runtimeMinutes(), 0U);
  p.onReading(battery(98, 0), t += 780000);
  EXPECT_EQ(p.runtimeMinutes(), 0U);
  p.onReading(battery(97, 0), t += 780000);
  EXPECT_EQ(p.runtimeMinutes(), 97U * 13U);  // 13 min per percent
  p.onReading(battery(97, 0), t += 60000);
  EXPECT_EQ(p.runtimeMinutes(), 97U * 13U);
}

TEST(PowerPolicy, DrainEstimateResetsOnGridChargeOrLoad) {
  const PowerReading breaks[] = {grid(98, 0), battery(99, 0), battery(98, 50)};
  for (const PowerReading& b : breaks) {
    PowerPolicy p;
    uint32_t t = 0;
    for (int soc = 100; soc >= 97; --soc) p.onReading(battery(static_cast<uint8_t>(soc), 0), t += 600000);
    ASSERT_GT(p.runtimeMinutes(), 0U);
    p.onReading(b, t += 60000);
    for (int i = 0; i < 12; ++i) p.onReading(battery(b.soc, 0), t += 60000);  // load average decays
    EXPECT_EQ(p.runtimeMinutes(), 0U);
  }
}
