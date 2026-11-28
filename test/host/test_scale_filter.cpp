#include <gtest/gtest.h>

#include <cmath>

#include "domain/scale_filter.hpp"

using namespace fsense::domain;

namespace {

// Feeds a constant (plus optional jitter pattern) at 10 Hz; returns how many publishes happened.
int feed(ScaleFilter& f, float grams, uint32_t& t_ms, int samples, float jitter = 0.0F) {
  int publishes = 0;
  for (int i = 0; i < samples; ++i) {
    const float v = grams + ((i % 2) != 0 ? jitter : -jitter);
    if (f.push(v, t_ms)) ++publishes;
    t_ms += 100;
  }
  return publishes;
}

}  // namespace

TEST(ScaleFilter, BecomesStableAfterWindow) {
  ScaleFilter f;
  uint32_t t = 0;
  EXPECT_EQ(feed(f, 1000.0F, t, 20), 0);  // 2 s < 3/4 of 3 s? no: 2.25 s needed
  EXPECT_GE(feed(f, 1000.0F, t, 10), 1);
  EXPECT_TRUE(f.stable());
  EXPECT_NEAR(f.stableValue(), 1000.0F, 0.01F);
}

TEST(ScaleFilter, NoiseAboveRangeIsNotStable) {
  ScaleFilter f;
  uint32_t t = 0;
  // +-3 g alternating: median of 5 keeps ~3 g swings -> range > 2 g
  int publishes = 0;
  for (int i = 0; i < 60; ++i) {
    const float v = 1000.0F + ((i / 3) % 2 == 0 ? 3.0F : -3.0F);
    if (f.push(v, t)) ++publishes;
    t += 100;
  }
  EXPECT_EQ(publishes, 0);
  EXPECT_FALSE(f.stable());
}

// Measured on the board under a 3 kg spool: sigma ~0.9 g, 2-3 g peak-to-peak in 3 s.
TEST(ScaleFilter, RealisticHx711NoiseIsStable) {
  ScaleFilter f;
  uint32_t t = 0;
  uint32_t lcg = 12345;
  auto uniform = [&lcg]() {
    lcg = lcg * 1664525U + 1013904223U;
    return static_cast<float>(lcg >> 8) / static_cast<float>(1U << 24) - 0.5F;
  };
  int stable_samples = 0;
  for (int i = 0; i < 200; ++i) {
    // Sum of 4 uniforms ~ normal; scaled to sigma ~1.2 g on raw samples.
    const float noise = (uniform() + uniform() + uniform() + uniform()) * 2.1F;
    f.push(3092.0F + noise, t);
    t += 100;
    if (i >= 40 && f.stable()) ++stable_samples;
  }
  EXPECT_GE(stable_samples, 155);  // >= ~97 % of the time after warm-up
  EXPECT_NEAR(f.stableValue(), 3092.0F, 0.5F);
}

TEST(ScaleFilter, SlowRampIsNotStable) {
  ScaleFilter f;
  uint32_t t = 0;
  int stable_samples = 0;
  for (int i = 0; i < 100; ++i) {
    f.push(1000.0F + 0.2F * static_cast<float>(i), t);  // 2 g/s, below the outlier gate
    t += 100;
    if (i >= 40 && f.stable()) ++stable_samples;
  }
  EXPECT_EQ(stable_samples, 0);
}

TEST(ScaleFilter, SingleSpikeIsRejected) {
  ScaleFilter f;
  uint32_t t = 0;
  feed(f, 1000.0F, t, 40);
  ASSERT_TRUE(f.stable());
  f.push(1500.0F, t);  // somebody tapped the box
  t += 100;
  EXPECT_NEAR(f.filtered(), 1000.0F, 0.01F);
  feed(f, 1000.0F, t, 5);
  EXPECT_TRUE(f.stable());
}

TEST(ScaleFilter, PersistentLevelChangeIsAccepted) {
  ScaleFilter f;
  uint32_t t = 0;
  feed(f, 1000.0F, t, 40);
  feed(f, 5.0F, t, 50);  // spool removed
  EXPECT_TRUE(f.stable());
  EXPECT_NEAR(f.stableValue(), 5.0F, 0.01F);
}

TEST(ScaleFilter, PublishesOnChangeAndPeriodically) {
  ScaleFilterConfig cfg;
  cfg.emit_interval_ms = 10000;
  ScaleFilter f(cfg);
  uint32_t t = 0;
  EXPECT_EQ(feed(f, 1000.0F, t, 30), 1);   // first stable value
  EXPECT_EQ(feed(f, 1000.0F, t, 50), 0);   // unchanged, interval not elapsed (5 s)
  EXPECT_EQ(feed(f, 1000.0F, t, 60), 1);   // 10 s interval elapsed
  EXPECT_GE(feed(f, 999.0F, t, 40), 1);    // changed by 1 g
}

TEST(ScaleFilter, IgnoresNonFinite) {
  ScaleFilter f;
  EXPECT_FALSE(f.push(std::nanf(""), 0));
  EXPECT_FALSE(f.hasValue());
}

TEST(ScaleFilter, ResetClearsState) {
  ScaleFilter f;
  uint32_t t = 0;
  feed(f, 1000.0F, t, 40);
  f.reset();
  EXPECT_FALSE(f.hasValue());
  EXPECT_FALSE(f.stable());
}
