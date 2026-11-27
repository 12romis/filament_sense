#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "protocol/evt_frame.hpp"

using namespace fsense::protocol;

TEST(EvtFrame, SingleFrame) {
  const std::string m = R"({"seq":1,"ok":true,"res":{}})";
  ASSERT_EQ(evtFrameCount(m.size(), 244), 1U);
  uint8_t out[244];
  const std::size_t n = evtFrame(m.data(), m.size(), 7, 0, 244, out);
  EXPECT_EQ(n, m.size() + 2);
  EXPECT_EQ(out[0], 0);  // no more fragments
  EXPECT_EQ(out[1], 7);
  EXPECT_EQ(std::string(reinterpret_cast<char*>(out + 2), m.size()), m);
}

TEST(EvtFrame, FragmentsAndReassembles) {
  std::string m(1000, 'x');
  m.front() = '{';
  m.back() = '}';
  const std::size_t payload = 20;  // default MTU 23
  const std::size_t count = evtFrameCount(m.size(), payload);
  EXPECT_EQ(count, 56U);  // 18 data bytes per frame
  EvtReassembler r;
  for (std::size_t i = 0; i < count; ++i) {
    uint8_t out[20];
    const std::size_t n = evtFrame(m.data(), m.size(), 42, i, payload, out);
    EXPECT_EQ(out[0] & kEvtMore, i + 1 < count ? kEvtMore : 0);
    EXPECT_EQ(r.push(out, n), i + 1 == count);
  }
  EXPECT_EQ(std::string(r.message(), r.length()), m);
}

TEST(EvtFrame, NewMessageIdRestartsAndBadInputs) {
  EvtReassembler r;
  const uint8_t partial[] = {kEvtMore, 1, 'a', 'b'};
  EXPECT_FALSE(r.push(partial, sizeof(partial)));
  const uint8_t whole[] = {0, 2, '{', '}'};
  ASSERT_TRUE(r.push(whole, sizeof(whole)));
  EXPECT_STREQ(r.message(), "{}");
  EXPECT_FALSE(r.push(whole, 1));
  EXPECT_EQ(evtFrameCount(10, 2), 0U);
  uint8_t out[8];
  EXPECT_EQ(evtFrame("x", 1, 0, 5, 8, out), 0U);
  EXPECT_EQ(evtFrameCount(0, 20), 1U);
}

TEST(EvtFrame, OverflowIsDropped) {
  EvtReassembler r;
  std::vector<uint8_t> frame(202, 'x');
  frame[0] = kEvtMore;
  frame[1] = 9;
  for (int i = 0; i < 11; ++i) r.push(frame.data(), frame.size());  // 2200 bytes
  frame[0] = 0;
  EXPECT_FALSE(r.push(frame.data(), frame.size()));
}

TEST(JsonEscape, EscapesSpecials) {
  char out[64];
  ASSERT_TRUE(jsonEscape("a\"b\\c\nd\te\x01 ї", out, sizeof(out)));
  EXPECT_STREQ(out, "a\\\"b\\\\c\\nd\\te\\u0001 ї");
  EXPECT_FALSE(jsonEscape("toolong", out, 4));
  EXPECT_STREQ(out, "");
  ASSERT_TRUE(jsonEscape(nullptr, out, sizeof(out)));
  EXPECT_STREQ(out, "");
}
