#include "domain/recent_files.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace fsense::domain {

bool RecentFiles::learn(const char* subtask_name, const char* param, const char* url) {
  if (subtask_name == nullptr || subtask_name[0] == '\0' || param == nullptr || param[0] == '\0') {
    return false;
  }

  char base[96];
  std::snprintf(base, sizeof(base), "%s", subtask_name);
  const std::size_t blen = std::strlen(base);
  if (blen > 4 && std::strcmp(base + blen - 4, ".3mf") == 0) base[blen - 4] = '\0';
  const char* plate_tag = std::strstr(param, "plate_");
  const int plate = plate_tag != nullptr ? std::atoi(plate_tag + 6) : 1;
  FixedStr<100> entry{};
  // Long names are cut so "_plate_N.gcode" always fits.
  char full[128];
  std::snprintf(full, sizeof(full), "%.80s_plate_%d.gcode", base, plate > 0 ? plate : 1);
  std::snprintf(entry.data(), entry.size(), "%.99s", full);

  if (count_ > 0 && strEqual(names_[0], entry)) {
    return false;
  }

  std::size_t shift_from = count_ < kMax ? count_ : kMax - 1;
  bool is_new = true;
  for (std::size_t i = 1; i < count_; ++i) {
    if (strEqual(names_[i], entry)) {
      shift_from = i;
      is_new = false;
      break;
    }
  }
  for (std::size_t i = shift_from; i > 0; --i) {
    names_[i] = names_[i - 1];
    urls_[i] = urls_[i - 1];
  }
  names_[0] = entry;
  std::snprintf(urls_[0].data(), urls_[0].size(), "%s", url != nullptr ? url : "");
  if (is_new && count_ < kMax) ++count_;
  return true;
}

void RecentFiles::append(const char* name, const char* url) {
  if (count_ >= kMax || name == nullptr || name[0] == '\0') return;
  std::snprintf(names_[count_].data(), names_[count_].size(), "%s", name);
  std::snprintf(urls_[count_].data(), urls_[count_].size(), "%s", url != nullptr ? url : "");
  ++count_;
}

const char* RecentFiles::findUrl(const char* name) const {
  if (name == nullptr) return nullptr;
  for (std::size_t i = 0; i < count_; ++i) {
    if (std::strcmp(names_[i].data(), name) == 0) {
      return urls_[i][0] != '\0' ? urls_[i].data() : nullptr;
    }
  }
  return nullptr;
}

}  // namespace fsense::domain
