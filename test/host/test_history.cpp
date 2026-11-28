#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <vector>

#include "history_ring/history_ring.hpp"
#include "protocol/history_record.hpp"

using namespace fsense;
using protocol::HistoryRecord;

namespace {

// NOR flash: erase sets bytes to 0xFF, write can only clear bits.
class FakeFlash : public history::FlashIO {
 public:
  explicit FakeFlash(uint32_t size) : mem_(size, 0x00) {}  // not erased: like a new partition
  bool read(uint32_t off, void* dst, std::size_t len) override {
    if (off + len > mem_.size()) return false;
    std::memcpy(dst, &mem_[off], len);
    return true;
  }
  bool write(uint32_t off, const void* src, std::size_t len) override {
    if (off + len > mem_.size()) return false;
    const auto* p = static_cast<const uint8_t*>(src);
    for (std::size_t i = 0; i < len; ++i) mem_[off + i] &= p[i];
    ++writes;
    return true;
  }
  bool eraseSector(uint32_t off) override {
    if (off % history::Ring::kSectorSize != 0 || off >= mem_.size()) return false;
    std::memset(&mem_[off], 0xFF, history::Ring::kSectorSize);
    ++erases;
    return true;
  }
  std::vector<uint8_t> mem_;
  int writes = 0;
  int erases = 0;
};

HistoryRecord rec(uint32_t ts) {
  HistoryRecord r;
  r.ts = ts;
  r.spool_id = 7;
  r.gross_g = 1000.0F - static_cast<float>(ts % 100);
  r.remaining_g = 800;
  r.temp_c_x100 = 2345;
  r.humidity_x100 = 3800;
  r.pressure_hpa_x10 = 10132;
  r.flags = protocol::history_flags::kWeightStable | protocol::history_flags::kEnvValid;
  return r;
}

std::vector<uint32_t> collect(history::Ring& ring, uint32_t since = 0) {
  std::vector<uint32_t> ts;
  ring.forEach(
      since,
      [](const HistoryRecord& r, void* c) {
        static_cast<std::vector<uint32_t>*>(c)->push_back(r.ts);
        return true;
      },
      &ts);
  return ts;
}

constexpr uint32_t kSlots = history::Ring::kSlotsPerSector;

}  // namespace

TEST(HistoryRecord, RoundTripAndCrc) {
  uint8_t b[protocol::kHistoryRecordSize];
  protocol::encodeHistory(rec(1795000000), b, true);
  HistoryRecord out;
  ASSERT_TRUE(protocol::decodeHistory(b, out, true));
  EXPECT_EQ(out.ts, 1795000000U);
  EXPECT_EQ(out.spool_id, 7U);
  EXPECT_EQ(out.temp_c_x100, 2345);
  EXPECT_EQ(out.flags, rec(0).flags);
  b[5] ^= 0x01;  // corrupt
  EXPECT_FALSE(protocol::decodeHistory(b, out, true));
  protocol::encodeHistory(rec(1), b, false);
  EXPECT_EQ(b[22], 0);
  EXPECT_EQ(b[23], 0);
  EXPECT_TRUE(protocol::decodeHistory(b, out, false));
}

TEST(HistoryRecord, NanAndNoneSurvive) {
  HistoryRecord r = rec(5);
  r.gross_g = std::nanf("");
  r.temp_c_x100 = protocol::kHistoryNone;
  uint8_t b[protocol::kHistoryRecordSize];
  protocol::encodeHistory(r, b, true);
  HistoryRecord out;
  ASSERT_TRUE(protocol::decodeHistory(b, out, true));
  EXPECT_TRUE(std::isnan(out.gross_g));
  EXPECT_EQ(out.temp_c_x100, protocol::kHistoryNone);
}

TEST(HistoryRing, FormatsAndAppends) {
  FakeFlash flash(8 * 4096);
  history::Ring ring(flash, 8 * 4096);
  ASSERT_TRUE(ring.mount());
  EXPECT_EQ(ring.count(), 0U);
  for (uint32_t t = 1; t <= 5; ++t) ASSERT_TRUE(ring.append(rec(t)));
  EXPECT_EQ(ring.count(), 5U);
  EXPECT_EQ(ring.oldestTs(), 1U);
  EXPECT_EQ(ring.newestTs(), 5U);
  EXPECT_EQ(collect(ring), (std::vector<uint32_t>{1, 2, 3, 4, 5}));
  EXPECT_EQ(collect(ring, 4), (std::vector<uint32_t>{4, 5}));
  EXPECT_EQ(ring.countSince(3), 3U);
}

TEST(HistoryRing, SurvivesRemount) {
  FakeFlash flash(8 * 4096);
  {
    history::Ring ring(flash, 8 * 4096);
    ASSERT_TRUE(ring.mount());
    for (uint32_t t = 1; t <= kSlots + 10; ++t) ASSERT_TRUE(ring.append(rec(t)));
  }
  history::Ring again(flash, 8 * 4096);
  ASSERT_TRUE(again.mount());
  EXPECT_EQ(again.count(), kSlots + 10);
  ASSERT_TRUE(again.append(rec(kSlots + 11)));
  const auto ts = collect(again);
  ASSERT_EQ(ts.size(), kSlots + 11);
  EXPECT_EQ(ts.front(), 1U);
  EXPECT_EQ(ts.back(), kSlots + 11);
}

TEST(HistoryRing, WrapsAroundDroppingOldestSector) {
  constexpr uint32_t kSectors = 4;
  FakeFlash flash(kSectors * 4096);
  history::Ring ring(flash, kSectors * 4096);
  ASSERT_TRUE(ring.mount());
  const uint32_t total = kSlots * kSectors + 5;  // fills the ring and starts over
  for (uint32_t t = 1; t <= total; ++t) ASSERT_TRUE(ring.append(rec(t)));
  const auto ts = collect(ring);
  // One sector (the oldest) was recycled: 3 full sectors + 5 newest records remain.
  EXPECT_EQ(ts.size(), kSlots * (kSectors - 1) + 5);
  EXPECT_EQ(ts.front(), kSlots + 1);
  EXPECT_EQ(ts.back(), total);
  EXPECT_EQ(ring.count(), ts.size());
  EXPECT_EQ(ring.oldestTs(), kSlots + 1);
  for (std::size_t i = 1; i < ts.size(); ++i) ASSERT_EQ(ts[i], ts[i - 1] + 1);
}

TEST(HistoryRing, TornRecordIsSkippedAndNotOverwritten) {
  FakeFlash flash(4 * 4096);
  {
    history::Ring ring(flash, 4 * 4096);
    ASSERT_TRUE(ring.mount());
    for (uint32_t t = 1; t <= 3; ++t) ring.append(rec(t));
  }
  // Power cut in the middle of writing slot 3: only half the bytes landed.
  uint8_t half[12];
  std::memset(half, 0x00, sizeof(half));
  flash.write(history::Ring::kHeaderSize + 3 * protocol::kHistoryRecordSize, half, sizeof(half));

  history::Ring ring(flash, 4 * 4096);
  ASSERT_TRUE(ring.mount());
  EXPECT_EQ(ring.count(), 3U);
  ASSERT_TRUE(ring.append(rec(10)));
  EXPECT_EQ(collect(ring), (std::vector<uint32_t>{1, 2, 3, 10}));
}

TEST(HistoryRing, ClearAndVisitorStop) {
  FakeFlash flash(4 * 4096);
  history::Ring ring(flash, 4 * 4096);
  ASSERT_TRUE(ring.mount());
  for (uint32_t t = 1; t <= 10; ++t) ring.append(rec(t));
  int seen = 0;
  ring.forEach(
      0, [](const HistoryRecord&, void* c) { return ++*static_cast<int*>(c) < 3; }, &seen);
  EXPECT_EQ(seen, 3);
  ASSERT_TRUE(ring.clear());
  EXPECT_EQ(ring.count(), 0U);
  EXPECT_TRUE(collect(ring).empty());
}

TEST(HistoryRing, RejectsTinyPartition) {
  FakeFlash flash(4096);
  history::Ring ring(flash, 4096);
  EXPECT_FALSE(ring.mount());
  EXPECT_FALSE(ring.append(rec(1)));
}
