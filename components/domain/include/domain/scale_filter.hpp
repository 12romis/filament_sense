#pragma once

// Weight pipeline (refactor plan §2.2): outlier rejection -> median of 5 ->
// sliding window -> stability detector (mean drift + sigma) -> "publish" decision.

#include <array>
#include <cstddef>
#include <cstdint>

namespace fsense::domain {

struct ScaleFilterConfig {
  float outlier_g = 50.0F;           // reject samples this far from the running median
  uint8_t outlier_accept_count = 10; // ...unless that many arrive in a row (real level change)
  uint32_t stable_window_ms = 3000;
  float stable_range_g = 2.0F;       // max mean drift between window halves and max sigma, g
  float emit_delta_g = 0.5F;
  uint32_t emit_interval_ms = 60000;
};

class ScaleFilter {
 public:
  explicit ScaleFilter(const ScaleFilterConfig& config = {});

  void configure(const ScaleFilterConfig& config);
  void reset();

  // Feed one sample in grams. Returns true when a stable value should be published.
  bool push(float grams, uint32_t now_ms);

  bool hasValue() const { return median_count_ > 0; }
  float filtered() const;  // median of the last accepted samples
  bool stable() const { return stable_; }
  float stableValue() const { return stable_value_; }

 private:
  static constexpr std::size_t kMedianN = 5;
  static constexpr std::size_t kWindowCapacity = 64;
  static constexpr std::size_t kMinStableSamples = 5;

  struct Sample {
    uint32_t t_ms;
    float value;
  };

  void clearBuffers();
  void evaluateWindow(uint32_t now_ms);

  ScaleFilterConfig config_;
  std::array<float, kMedianN> median_buf_{};
  std::size_t median_count_ = 0;
  std::size_t median_head_ = 0;
  std::array<Sample, kWindowCapacity> window_{};
  std::size_t window_head_ = 0;   // index of the oldest sample
  std::size_t window_count_ = 0;
  uint8_t reject_streak_ = 0;

  bool stable_ = false;
  float stable_value_ = 0.0F;
  bool has_emitted_ = false;
  float last_emitted_ = 0.0F;
  uint32_t last_emit_ms_ = 0;
};

}  // namespace fsense::domain
