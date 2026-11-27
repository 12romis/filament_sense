#pragma once

// Fixed-capacity, NUL-terminated strings for trivially copyable domain structs (ADR 0002).

#include <array>
#include <cstddef>
#include <cstring>

namespace fsense::domain {

template <std::size_t N>
using FixedStr = std::array<char, N>;

// Copies src into dst; returns false (and leaves dst untouched) when src does not fit.
template <std::size_t N>
bool assignStr(FixedStr<N>& dst, const char* src) {
  if (src == nullptr) {
    return false;
  }
  const std::size_t len = std::strlen(src);
  if (len >= N) {
    return false;
  }
  std::memcpy(dst.data(), src, len + 1);
  return true;
}

template <std::size_t N>
bool strEmpty(const FixedStr<N>& s) {
  return s[0] == '\0';
}

template <std::size_t N>
bool strEqual(const FixedStr<N>& a, const FixedStr<N>& b) {
  return std::strncmp(a.data(), b.data(), N) == 0;
}

}  // namespace fsense::domain
