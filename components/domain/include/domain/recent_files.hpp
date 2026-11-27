#pragma once

// Most-recent-first list of printable files for "reprint" (port of Application::addReprintFile).
// Entries look like "<3mf base>_plate_<N>.gcode"; the original URL is kept alongside.

#include <array>
#include <cstddef>

#include "domain/fixed_string.hpp"

namespace fsense::domain {

class RecentFiles {
 public:
  static constexpr std::size_t kMax = 10;

  // Returns true when the list or a URL changed and should be persisted.
  bool learn(const char* subtask_name, const char* param, const char* url);

  // Raw append used when loading from flash (keeps order, ignores overflow).
  void append(const char* name, const char* url);
  void clear() { count_ = 0; }

  std::size_t size() const { return count_; }
  const char* name(std::size_t i) const { return names_[i].data(); }
  const char* url(std::size_t i) const { return urls_[i].data(); }
  const char* findUrl(const char* name) const;  // nullptr when unknown or empty

 private:
  std::array<FixedStr<100>, kMax> names_{};
  std::array<FixedStr<160>, kMax> urls_{};
  std::size_t count_ = 0;
};

}  // namespace fsense::domain
