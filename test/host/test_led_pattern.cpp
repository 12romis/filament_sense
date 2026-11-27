#include <gtest/gtest.h>

#include "status_led/led_pattern.hpp"

using namespace fsense::drivers;

TEST(LedPattern, SteadyPatterns) {
  EXPECT_FALSE(ledLevel(LedPattern::kOff, 123));
  EXPECT_TRUE(ledLevel(LedPattern::kOn, 123));
}

TEST(LedPattern, AdvertisingShortFlash) {
  EXPECT_TRUE(ledLevel(LedPattern::kAdvertising, 50));
  EXPECT_FALSE(ledLevel(LedPattern::kAdvertising, 150));
  EXPECT_TRUE(ledLevel(LedPattern::kAdvertising, 2050));
}

TEST(LedPattern, PairingBlink) {
  EXPECT_TRUE(ledLevel(LedPattern::kPairing, 100));
  EXPECT_FALSE(ledLevel(LedPattern::kPairing, 300));
}

TEST(LedPattern, ErrorTripleFlash) {
  int on_edges = 0;
  bool prev = false;
  for (uint32_t t = 0; t < 2000; t += 10) {
    const bool level = ledLevel(LedPattern::kError, t);
    if (level && !prev) ++on_edges;
    prev = level;
  }
  EXPECT_EQ(on_edges, 3);
}
