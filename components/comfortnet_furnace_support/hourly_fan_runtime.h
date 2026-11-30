#pragma once

#include <algorithm>
#include <cstdint>

namespace hourly_fan_runtime {

enum class Blower { UNKNOWN, OFF, ON };

inline Blower blower_state(float fan_percent, float airflow_cfm) {
  const bool fan_valid = fan_percent >= 0 && fan_percent <= 100;
  const bool airflow_valid = airflow_cfm >= 0 && airflow_cfm < 65535;
  if ((fan_valid && fan_percent > 0) || (airflow_valid && airflow_cfm > 0)) return Blower::ON;
  if ((fan_valid && fan_percent == 0) || (airflow_valid && airflow_cfm == 0)) return Blower::OFF;
  return Blower::UNKNOWN;
}

class Runtime {
 public:
  static constexpr uint32_t MINUTE_MS = 60000;
  static constexpr uint32_t HOUR_MS = 60 * MINUTE_MS;
  // Status is normally polled every 10 s. Never extrapolate through a bus outage.
  static constexpr uint32_t MAX_SAMPLE_AGE_MS = 45000;
  static constexpr uint32_t TOP_UP_PROOF_TIMEOUT_MS = MINUTE_MS;

  void observe(uint32_t now, Blower blower) {
    if (!started_) {
      if (blower == Blower::UNKNOWN) return;
      started_ = true;
      cursor_ = now;
    }
    advance(now);
    sample_at_ = now;
    blower_ = blower;
    if (blower == Blower::ON) {
      top_up_unconfirmed_ = false;
      top_up_proof_at_ = now;
    }
  }

  bool poll(uint32_t now) {
    advance(now);
    const bool updated = report_pending_;
    report_pending_ = false;
    return updated;
  }

  bool last_hour_valid() const { return last_hour_valid_; }
  uint32_t last_hour_ms() const { return last_hour_ms_; }
  bool top_up_unconfirmed() const { return top_up_unconfirmed_; }

  // Track only locally accepted automatic circulation requests, not independent fan calls.
  void track_top_up(uint32_t now, bool active) {
    if (active && !top_up_active_) top_up_proof_at_ = now;
    top_up_active_ = active;
  }

  bool needs_fan(uint32_t now, float target_minutes, bool circulation_allowed,
                 int heat_percent, int cool_percent) {
    advance(now);
    if (top_up_active_ && now - top_up_proof_at_ >= TOP_UP_PROOF_TIMEOUT_MS) {
      // Fresh OFF reports are usable telemetry but do not pay down the runtime deficit.
      // Don't keep renewing the fan indefinitely. A later ON sample allows another attempt.
      top_up_unconfirmed_ = true;
    }
    if (!circulation_allowed || heat_percent > 0 || cool_percent > 0 || !last_hour_valid_ ||
        !hour_valid_ || !fresh(now) || top_up_unconfirmed_ || !(target_minutes > 0 && target_minutes <= 60)) return false;
    // Runtime in this hour, including thermal calls, pays off the previous hour's deficit.
    return last_hour_ms_ + runtime_ms_ < static_cast<uint32_t>(target_minutes * MINUTE_MS);
  }

 private:
  bool fresh(uint32_t now) const {
    return blower_ != Blower::UNKNOWN && now - sample_at_ < MAX_SAMPLE_AGE_MS;
  }

  void advance(uint32_t now) {
    if (!started_) return;
    while (cursor_ != now) {
      const uint32_t span = std::min(now - cursor_, HOUR_MS - elapsed_ms_);
      const uint32_t known = fresh(cursor_) ? std::min(span, MAX_SAMPLE_AGE_MS - (cursor_ - sample_at_)) : 0;
      if (known != span) hour_valid_ = false;
      if (blower_ == Blower::ON) runtime_ms_ += known;
      cursor_ += span;
      elapsed_ms_ += span;
      if (elapsed_ms_ == HOUR_MS) {
        last_hour_ms_ = runtime_ms_;
        last_hour_valid_ = hour_valid_;
        report_pending_ = true;
        elapsed_ms_ = runtime_ms_ = 0;
        hour_valid_ = true;
      }
    }
    // Once stale, stay stale until a new report (including across the uptime wrap).
    if (!fresh(now)) blower_ = Blower::UNKNOWN;
  }

  bool started_{false};
  bool hour_valid_{true};
  bool last_hour_valid_{false};
  bool report_pending_{false};
  bool top_up_active_{false};
  bool top_up_unconfirmed_{false};
  Blower blower_{Blower::UNKNOWN};
  uint32_t cursor_{0};
  uint32_t sample_at_{0};
  uint32_t top_up_proof_at_{0};
  uint32_t elapsed_ms_{0};
  uint32_t runtime_ms_{0};
  uint32_t last_hour_ms_{0};
};

inline Runtime &runtime() {
  static Runtime state;
  return state;
}

}  // namespace hourly_fan_runtime
