#include "buttons/button_logic.hpp"

namespace fsense::drivers {

ButtonEvent ButtonLogic::update(bool raw_pressed, uint32_t now_ms) {
  if (raw_pressed != candidate_) {
    candidate_ = raw_pressed;
    candidate_since_ms_ = now_ms;
  }

  if (candidate_ != stable_ && (now_ms - candidate_since_ms_) >= timing_.debounce_ms) {
    stable_ = candidate_;
    if (stable_) {
      pressed_since_ms_ = now_ms;
      long_fired_ = false;
    } else if (!long_fired_) {
      return ButtonEvent::kShortPress;
    }
  }

  if (stable_ && !long_fired_ && (now_ms - pressed_since_ms_) >= timing_.long_press_ms) {
    long_fired_ = true;
    return ButtonEvent::kLongPress;
  }
  return ButtonEvent::kNone;
}

}  // namespace fsense::drivers
