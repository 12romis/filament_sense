#pragma once

// Debounce + short/long press detection. Pure C++, host-tested.

#include <cstdint>

namespace fsense::drivers {

enum class ButtonEvent : uint8_t { kNone = 0, kShortPress, kLongPress };

struct ButtonTiming {
  uint32_t debounce_ms = 30;
  uint32_t long_press_ms = 3000;
};

class ButtonLogic {
 public:
  ButtonLogic() = default;
  explicit ButtonLogic(const ButtonTiming& timing) : timing_(timing) {}

  // Call periodically with the raw pressed state. Long press fires once while held;
  // a short press fires on release.
  ButtonEvent update(bool raw_pressed, uint32_t now_ms);

  bool pressed() const { return stable_; }

 private:
  ButtonTiming timing_;
  bool candidate_ = false;
  uint32_t candidate_since_ms_ = 0;
  bool stable_ = false;
  uint32_t pressed_since_ms_ = 0;
  bool long_fired_ = false;
};

}  // namespace fsense::drivers
