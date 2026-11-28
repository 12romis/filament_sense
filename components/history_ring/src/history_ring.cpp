#include "history_ring/history_ring.hpp"

#include <cstring>

namespace fsense::history {

using protocol::HistoryRecord;
using protocol::kHistoryRecordSize;

Ring::Ring(FlashIO& flash, uint32_t size_bytes) : flash_(flash), sectors_(size_bytes / kSectorSize) {
  if (sectors_ > kMaxSectors) sectors_ = kMaxSectors;
}

bool Ring::readHeader(uint32_t sector, uint32_t& seq) {
  Header h{};
  if (!flash_.read(sector * kSectorSize, &h, sizeof(h))) return false;
  if (h.magic != kMagic || (h.seq ^ h.inv_seq) != 0xFFFFFFFFU) return false;
  seq = h.seq;
  return true;
}

bool Ring::writeHeader(uint32_t sector, uint32_t seq) {
  const Header h{kMagic, seq, ~seq, 0};
  return flash_.write(sector * kSectorSize, &h, sizeof(h));
}

bool Ring::loadSector(uint32_t sector) { return flash_.read(sector * kSectorSize, buf_, kSectorSize); }

bool Ring::slotEmpty(uint32_t slot) const {
  const uint8_t* p = &buf_[kHeaderSize + slot * kHistoryRecordSize];
  for (std::size_t i = 0; i < kHistoryRecordSize; ++i) {
    if (p[i] != 0xFF) return false;
  }
  return true;
}

bool Ring::slotRecord(uint32_t slot, HistoryRecord& out) const {
  return protocol::decodeHistory(&buf_[kHeaderSize + slot * kHistoryRecordSize], out, true);
}

bool Ring::mount() {
  mounted_ = false;
  if (sectors_ < 2) return false;
  bool found = false;
  for (uint32_t s = 0; s < sectors_; ++s) {
    uint32_t seq = 0;
    if (readHeader(s, seq) && (!found || seq > cur_seq_)) {
      found = true;
      cur_seq_ = seq;
      cur_sector_ = s;
    }
  }
  if (!found) {
    // Fresh or foreign partition: start clean.
    cur_sector_ = 0;
    cur_seq_ = 1;
    if (!flash_.eraseSector(0) || !writeHeader(0, cur_seq_)) return false;
  }
  if (!loadSector(cur_sector_)) return false;
  write_slot_ = kSlotsPerSector;
  for (uint32_t i = 0; i < kSlotsPerSector; ++i) {
    if (slotEmpty(i)) {
      write_slot_ = i;  // torn records before it count as used and are skipped on read
      break;
    }
  }
  mounted_ = true;
  rescanStats();
  return true;
}

void Ring::rescanStats() {
  count_ = 0;
  oldest_ts_ = 0;
  newest_ts_ = 0;
  struct Ctx {
    Ring* self;
  } ctx{this};
  forEach(
      0,
      [](const HistoryRecord& r, void* c) {
        Ring* self = static_cast<Ctx*>(c)->self;
        if (self->count_ == 0) self->oldest_ts_ = r.ts;
        self->newest_ts_ = r.ts;
        ++self->count_;
        return true;
      },
      &ctx);
}

bool Ring::append(const HistoryRecord& record) {
  if (!mounted_) return false;
  if (write_slot_ >= kSlotsPerSector) {
    // The next sector holds the oldest data; it is erased and reused.
    const uint32_t next = nextSector(cur_sector_);
    if (!flash_.eraseSector(next * kSectorSize)) return false;
    cur_sector_ = next;
    ++cur_seq_;
    if (!writeHeader(cur_sector_, cur_seq_)) return false;
    write_slot_ = 0;
    rescanStats();  // a full pass once per ~14 h of records is cheap next to the erase
  }
  uint8_t bytes[kHistoryRecordSize];
  protocol::encodeHistory(record, bytes, true);
  if (!flash_.write(slotOffset(cur_sector_, write_slot_), bytes, sizeof(bytes))) return false;
  ++write_slot_;
  if (count_ == 0) oldest_ts_ = record.ts;
  newest_ts_ = record.ts;
  ++count_;
  return true;
}

bool Ring::clear() {
  for (uint32_t s = 0; s < sectors_; ++s) {
    if (!flash_.eraseSector(s * kSectorSize)) return false;
  }
  return mount();
}

void Ring::forEach(uint32_t since, Visitor visitor, void* ctx) {
  if (!mounted_) return;
  // Oldest sector is the one after the current one (if valid); walk the ring once.
  for (uint32_t k = 1; k <= sectors_; ++k) {
    const uint32_t s = (cur_sector_ + k) % sectors_;
    uint32_t seq = 0;
    if (!readHeader(s, seq) || seq > cur_seq_ || cur_seq_ - seq >= sectors_) continue;
    if (!loadSector(s)) continue;
    for (uint32_t i = 0; i < kSlotsPerSector; ++i) {
      if (slotEmpty(i)) break;  // slots are filled in order
      HistoryRecord r;
      if (!slotRecord(i, r) || r.ts < since) continue;
      if (!visitor(r, ctx)) return;
    }
  }
}

uint32_t Ring::countSince(uint32_t since) {
  uint32_t n = 0;
  forEach(
      since,
      [](const HistoryRecord&, void* c) {
        ++*static_cast<uint32_t*>(c);
        return true;
      },
      &n);
  return n;
}

}  // namespace fsense::history
