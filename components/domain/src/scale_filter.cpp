#include "domain/scale_filter.hpp"

#include <algorithm>
#include <cmath>

namespace fsense::domain {

ScaleFilter::ScaleFilter(const ScaleFilterConfig& config) : config_(config) {}

void ScaleFilter::configure(const ScaleFilterConfig& config) {
  config_ = config;
  reset();
}

void ScaleFilter::reset() {
  clearBuffers();
  has_emitted_ = false;
  last_emitted_ = 0.0F;
  last_emit_ms_ = 0;
}

void ScaleFilter::clearBuffers() {
  median_count_ = 0;
  median_head_ = 0;
  window_head_ = 0;
  window_count_ = 0;
  reject_streak_ = 0;
  stable_ = false;
}

float ScaleFilter::filtered() const {
  // Insertion sort: at most 5 elements, and std::sort on a partial range trips GCC 15 -Warray-bounds.
  std::array<float, kMedianN> sorted{};
  for (std::size_t i = 0; i < median_count_; ++i) {
    const float v = median_buf_[i];
    std::size_t j = i;
    while (j > 0 && sorted[j - 1] > v) {
      sorted[j] = sorted[j - 1];
      --j;
    }
    sorted[j] = v;
  }
  return sorted[median_count_ / 2];
}

bool ScaleFilter::push(float grams, uint32_t now_ms) {
  if (!std::isfinite(grams)) {
    return false;
  }

  if (median_count_ >= 3 && std::fabs(grams - filtered()) > config_.outlier_g) {
    if (++reject_streak_ < config_.outlier_accept_count) {
      return false;
    }
    clearBuffers();  // persistent new level: spool placed or removed
  }
  reject_streak_ = 0;

  median_buf_[median_head_] = grams;
  median_head_ = (median_head_ + 1) % kMedianN;
  median_count_ = std::min(median_count_ + 1, kMedianN);

  if (window_count_ == kWindowCapacity) {
    window_head_ = (window_head_ + 1) % kWindowCapacity;
    --window_count_;
  }
  window_[(window_head_ + window_count_) % kWindowCapacity] = {now_ms, filtered()};
  ++window_count_;

  evaluateWindow(now_ms);
  if (!stable_) {
    return false;
  }

  const bool changed = !has_emitted_ || std::fabs(stable_value_ - last_emitted_) >= config_.emit_delta_g;
  const bool due = has_emitted_ && (now_ms - last_emit_ms_) >= config_.emit_interval_ms;
  if (!changed && !due) {
    return false;
  }
  has_emitted_ = true;
  last_emitted_ = stable_value_;
  last_emit_ms_ = now_ms;
  return true;
}

void ScaleFilter::evaluateWindow(uint32_t now_ms) {
  while (window_count_ > 0 && (now_ms - window_[window_head_].t_ms) > config_.stable_window_ms) {
    window_head_ = (window_head_ + 1) % kWindowCapacity;
    --window_count_;
  }

  const bool was_stable = stable_;
  stable_ = false;
  if (window_count_ < kMinStableSamples) {
    return;
  }
  const uint32_t span_ms = now_ms - window_[window_head_].t_ms;
  if (span_ms < config_.stable_window_ms * 3 / 4) {
    return;
  }

  // Range (max - min) is too strict for a 3 kg load: HX711 noise alone gives sigma ~0.9 g
  // and 2-3 g peak-to-peak in 3 s. Instead require that the mean does not drift between the
  // older and newer half of the window and that the scatter stays small.
  const std::size_t half = window_count_ / 2;
  double sum_old = 0.0;
  double sum_new = 0.0;
  for (std::size_t i = 0; i < window_count_; ++i) {
    const double v = window_[(window_head_ + i) % kWindowCapacity].value;
    (i < half ? sum_old : sum_new) += v;
  }
  const double mean = (sum_old + sum_new) / static_cast<double>(window_count_);
  const double drift = std::fabs(sum_new / static_cast<double>(window_count_ - half) -
                                 sum_old / static_cast<double>(half));
  double sq = 0.0;
  for (std::size_t i = 0; i < window_count_; ++i) {
    const double d = window_[(window_head_ + i) % kWindowCapacity].value - mean;
    sq += d * d;
  }
  const double sigma = std::sqrt(sq / static_cast<double>(window_count_));
  // Hysteresis: once stable, noise right at the threshold must not make it flicker.
  const double limit = config_.stable_range_g * (was_stable ? 1.5 : 1.0);
  if (drift <= limit && sigma <= limit) {
    stable_ = true;
    stable_value_ = static_cast<float>(mean);
  }
}

}  // namespace fsense::domain
