#pragma once

// AC50P register map (IoT protocol V2, checked on the device under load, docs/bluetti-plan.md §0).

#include <cstddef>
#include <cstdint>

#include "domain/power_policy.hpp"

namespace fsense::bluetti {

struct RegisterRange {
  uint16_t address;
  uint16_t count;
};

// Register blocks read on every poll, in this order.
inline constexpr RegisterRange kAc50pPoll[] = {
    {102, 3},   // 102 soc, 103 ?, 104 time left x0.1 h
    {140, 7},   // 140 dc out, 142 ac out, 144 dc in (PV), 146 ac in (grid)
    {1314, 1},  // grid voltage x0.1 V
    {2011, 2},  // ac output on, dc output on
};
inline constexpr std::size_t kAc50pPollBlocks = sizeof(kAc50pPoll) / sizeof(kAc50pPoll[0]);

// Device type register block: "AC50P" as byte-swapped ASCII.
inline constexpr RegisterRange kDeviceType = {110, 6};

// Collects the words of the poll blocks into a reading.
class Ac50pReading {
 public:
  void setBlock(std::size_t block, const uint16_t* words);
  bool complete() const { return seen_ == (1U << kAc50pPollBlocks) - 1U; }
  domain::PowerReading reading() const { return r_; }

 private:
  domain::PowerReading r_{};
  uint32_t seen_ = 0;
};

// "AC50P" from the type block (each word holds two characters, low byte first).
bool deviceTypeIs(const uint16_t words[6], const char* expected);

}  // namespace fsense::bluetti
