#pragma once

// Layout: N sectors of 4 KB. Each sector = 16-byte header {magic, seq, ~seq, 0} + 170 records.
// The writer fills the sector with the highest seq; when full it erases the next sector
// (the oldest) and gives it seq + 1. Erased slots read as 0xFF. Not thread-safe: wrap it.

#include <cstddef>
#include <cstdint>

#include "protocol/history_record.hpp"

namespace fsense::history {

class FlashIO {
 public:
  virtual ~FlashIO() = default;
  virtual bool read(uint32_t offset, void* dst, std::size_t len) = 0;
  virtual bool write(uint32_t offset, const void* src, std::size_t len) = 0;
  virtual bool eraseSector(uint32_t offset) = 0;  // offset is sector-aligned
};

class Ring {
 public:
  static constexpr uint32_t kSectorSize = 4096;
  static constexpr uint32_t kHeaderSize = 16;
  static constexpr uint32_t kSlotsPerSector =
      (kSectorSize - kHeaderSize) / protocol::kHistoryRecordSize;  // 170
  static constexpr uint32_t kMagic = 0x31485346;                   // "FSH1"
  static constexpr uint32_t kMaxSectors = 256;

  // Called for each record with ts >= since, oldest first; return false to stop.
  using Visitor = bool (*)(const protocol::HistoryRecord& record, void* ctx);

  Ring(FlashIO& flash, uint32_t size_bytes);

  // Scans the partition; formats it when no valid sector exists.
  bool mount();
  bool append(const protocol::HistoryRecord& record);
  bool clear();

  uint32_t count() const { return count_; }
  uint32_t oldestTs() const { return oldest_ts_; }
  uint32_t newestTs() const { return newest_ts_; }
  uint32_t capacity() const { return sectors_ * kSlotsPerSector; }

  uint32_t countSince(uint32_t since);
  void forEach(uint32_t since, Visitor visitor, void* ctx);

 private:
  struct Header {
    uint32_t magic;
    uint32_t seq;
    uint32_t inv_seq;
    uint32_t reserved;
  };

  bool readHeader(uint32_t sector, uint32_t& seq);
  bool writeHeader(uint32_t sector, uint32_t seq);
  bool loadSector(uint32_t sector);  // into buf_
  uint32_t slotOffset(uint32_t sector, uint32_t slot) const {
    return sector * kSectorSize + kHeaderSize + slot * protocol::kHistoryRecordSize;
  }
  bool slotEmpty(uint32_t slot) const;
  bool slotRecord(uint32_t slot, protocol::HistoryRecord& out) const;
  uint32_t nextSector(uint32_t s) const { return (s + 1) % sectors_; }
  void rescanStats();

  FlashIO& flash_;
  uint32_t sectors_;
  bool mounted_ = false;
  uint32_t cur_sector_ = 0;
  uint32_t cur_seq_ = 0;
  uint32_t write_slot_ = 0;
  uint32_t count_ = 0;
  uint32_t oldest_ts_ = 0;
  uint32_t newest_ts_ = 0;
  uint8_t buf_[kSectorSize] = {};
};

}  // namespace fsense::history
