#include <gtest/gtest.h>

#include "buttons/button_logic.hpp"

using namespace fsense::drivers;

namespace {

ButtonEvent hold(ButtonLogic& b, bool pressed, uint32_t& t, uint32_t duration_ms) {
  ButtonEvent last = ButtonEvent::kNone;
  for (uint32_t end = t + duration_ms; t < end; t += 10) {
    const ButtonEvent e = b.update(pressed, t);
    if (e != ButtonEvent::kNone) last = e;
  }
  return last;
}

}  // namespace

TEST(ButtonLogic, ShortPressOnRelease) {
  ButtonLogic b;
  uint32_t t = 0;
  EXPECT_EQ(hold(b, true, t, 200), ButtonEvent::kNone);
  EXPECT_TRUE(b.pressed());
  EXPECT_EQ(hold(b, false, t, 100), ButtonEvent::kShortPress);
}

TEST(ButtonLogic, BounceIsIgnored) {
  ButtonLogic b;
  uint32_t t = 0;
  for (int i = 0; i < 5; ++i) {
    EXPECT_EQ(b.update(i % 2 == 0, t), ButtonEvent::kNone);
    t += 10;  // flips faster than the 30 ms debounce
  }
  EXPECT_FALSE(b.pressed());
}

TEST(ButtonLogic, LongPressFiresOnceWhileHeld) {
  ButtonLogic b;
  uint32_t t = 0;
  EXPECT_EQ(hold(b, true, t, 3100), ButtonEvent::kLongPress);
  EXPECT_EQ(hold(b, true, t, 2000), ButtonEvent::kNone);
  EXPECT_EQ(hold(b, false, t, 100), ButtonEvent::kNone);  // no short press after long
}

TEST(ButtonLogic, CustomTiming) {
  ButtonLogic b(ButtonTiming{10, 500});
  uint32_t t = 0;
  EXPECT_EQ(hold(b, true, t, 600), ButtonEvent::kLongPress);
}
