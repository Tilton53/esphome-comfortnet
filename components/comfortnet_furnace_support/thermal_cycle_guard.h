#pragma once

#include <cmath>
#include <cstdint>

namespace thermal_cycle_guard {

inline int pid_percent(float output, float cutoff_percent) {
  if (!std::isfinite(output) || output <= 0 || output < cutoff_percent / 100.0f) return 0;
  return output >= 1.0f ? 100 : static_cast<int>(std::round(output * 100.0f));
}

class Guard {
 public:
  static constexpr uint32_t MAX_OFF_MS = 60 * 60000U;

  explicit Guard(uint32_t now) : stopped_at_(now) {}

  void tick(uint32_t now) {
    // Retire the timestamp before a full millis() wrap can make it recent again.
    if (waiting_ && now - stopped_at_ >= MAX_OFF_MS) waiting_ = false;
  }

  bool off_time_pending(uint32_t now, uint32_t minimum_off_ms) const {
    return waiting_ && now - stopped_at_ < minimum_off_ms;
  }

  bool inhibit(int heat, int cool, uint32_t now, uint32_t minimum_off_ms) const {
    // A change of direction must first clear the old demand, even with a zero setting.
    return (heat > 0 && cool > 0) || (heat > 0 && cooling_) || (cool > 0 && heating_) ||
           ((heat > 0 || cool > 0) && off_time_pending(now, minimum_off_ms));
  }

  void observe(uint32_t now, int heat, bool heat_accepted, int cool, bool cool_accepted) {
    const bool was_active = heating_ || cooling_;
    if (heat_accepted) heating_ = heat > 0;
    if (cool_accepted) cooling_ = cool > 0;
    if (heating_ || cooling_) {
      waiting_ = false;
    } else if (was_active) {
      waiting_ = true;
      stopped_at_ = now;
    }
  }

 private:
  uint32_t stopped_at_;
  bool waiting_{true};
  bool heating_{false};
  bool cooling_{false};
};

}  // namespace thermal_cycle_guard
