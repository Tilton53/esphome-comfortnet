#pragma once

#include "esphome/components/pid/pid_autotuner.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"

#include <cmath>
#include <cstdint>
#include <optional>

namespace manual_autotune {

constexpr uint32_t RECORD_KEY = 0x6b491972U;
constexpr uint32_t MAX_RUN_MS = 20 * 60 * 1000;
constexpr uint32_t CONFIRM_MS = 35000;
constexpr int RELAY_PCT = 10;
constexpr const char *TAG = "pid_trial";

enum class Record : uint8_t {
  CLEAR, RUNNING, GRACEFUL_REBOOT, USER_STOP, MODE_CHANGE, INPUT_LOST, STATUS_LOST,
  BOARD_FAULT, COMPETING, LIMIT, NO_RESPONSE, TIMEOUT, COMMAND_REJECTED, RESULT, INVALID_RESULT
};

inline const char *reason(Record value) {
  switch (value) {
    case Record::RUNNING: return "active at interruption; reset/power cause unknown";
    case Record::GRACEFUL_REBOOT: return "shutdown hook ran while trial was active";
    case Record::USER_STOP: return "operator stopped trial";
    case Record::MODE_CHANGE: return "mode or target changed";
    case Record::INPUT_LOST: return "missing, invalid or stale process sensor";
    case Record::STATUS_LOST: return "primary authority or fresh board status lost";
    case Record::BOARD_FAULT: return "board reported a fault";
    case Record::COMPETING: return "competing board demand or actual";
    case Record::LIMIT: return "near-target or supply guard";
    case Record::NO_RESPONSE: return "board did not confirm relay phase";
    case Record::TIMEOUT: return "trial timed out";
    case Record::COMMAND_REJECTED: return "local demand request rejected";
    case Record::RESULT: return "proposal logged, not applied";
    case Record::INVALID_RESULT: return "invalid tuner proposal";
    default: return "none";
  }
}

struct Inputs {
  uint32_t now, board_seq, sample_seq;
  bool heat_mode, sensors_ok, supply_ok, board_fresh, fault, competing, local_idle;
  float target_c, hallway_f;
  uint8_t heat_actual, heat_requested, cool_actual;

  bool idle() const { return board_fresh && heat_actual == 0 && cool_actual == 0 && heat_requested == 0; }
  bool blocked(int output) const {
    const float target_f = target_c * (9.0f / 5.0f) + 32.0f;
    return !supply_ok || hallway_f >= target_f + 0.3f ||
           (output > 0 && output < 15 && hallway_f >= target_f - 0.2f);
  }
};

struct Proposal {
  float kp, ki, kd;
};

class Trial {
 public:
  void boot() {
    if (!esphome::global_preferences) return;
    pref_ = esphome::global_preferences->make_preference<uint8_t>(RECORD_KEY, true);
    ready_ = true;
    uint8_t value = 0;
    if (pref_.load(&value) && value != 0) {
      recovery_ = true;
      ESP_LOGW(TAG, "Previous PID trial interrupted or reboot required: %s. Waiting for board idle; no auto-resume.",
               value <= static_cast<uint8_t>(Record::INVALID_RESULT) ? reason(static_cast<Record>(value)) : "unknown record");
    }
  }

  bool active() const { return tuner_.has_value(); }
  bool owns_demands() const { return active() || locked_ || recovery_; }

  std::optional<Proposal> take_proposal() {
    const auto result = proposal_;
    proposal_.reset();
    return result;
  }

  const char *start(const Inputs &in, bool commissioned) {
    if (!commissioned) return "fixed-open heat trial not commissioned";
    if (owns_demands()) return "trial already active, locked until reboot, or recovering";
    if (!in.heat_mode || !std::isfinite(in.target_c)) return "select normal PID HEAT and a valid target";
    if (!in.sensors_ok) return "process sensors not fresh and in agreement";
    if (!in.idle() || in.fault || in.competing || !in.local_idle) return "primary board not confirmed idle/fault-free or local demand pending";
    if (in.blocked(RELAY_PCT)) return "near-target or supply guard blocks the trial";
    if (!write(Record::RUNNING)) return "interruption marker could not be synced and read back";
    tuner_.emplace();
    tuner_->set_noiseband(0.05f);
    tuner_->set_output_positive(RELAY_PCT / 100.0f);
    tuner_->set_output_negative(0.0f);
    target_ = in.target_c;
    started_ = in.now;
    phase_seq_ = in.board_seq;
    phase_since_ = in.now;
    sample_seq_ = in.sample_seq - 1;
    return nullptr;
  }

  void stop(Record why) {
    if (!active()) return;
    tuner_.reset();  // Standalone public tuner; no PID climate or gain setters involved.
    output_ = 0;
    locked_ = true;
    if (!write(why)) {
      ESP_LOGE(TAG, "Could not persist stop reason; previous marker may remain");
    }
    ESP_LOGW(TAG, "PID trial ended: %s; requesting zero, Restart ESP required. Board stop is not implied.", reason(why));
  }

  void shutdown() { stop(Record::GRACEFUL_REBOOT); }

  // Call after the supervisor requested zero. A later fresh board sample is
  // required, even if a cached zero or an earlier sample is available now.
  void after_recovery_zero(const Inputs &in, bool accepted) {
    if (!recovery_ || !accepted) return;
    if (!zero_requested_) {
      zero_requested_ = true;
      recovery_seq_ = in.board_seq;
    } else if (in.board_seq != recovery_seq_ && in.idle() && !in.competing && !in.fault) {
      if (write(Record::CLEAR)) {
        recovery_ = false;
        ESP_LOGI(TAG, "Fresh post-request board heat/cool actuals are zero; normal supervision may resume");
      } else {
        // Fail closed without a flash write on every subsequent supervisor tick.
        recovery_ = false;
        locked_ = true;
        ESP_LOGE(TAG, "Could not clear PID trial marker; Restart ESP required");
      }
    }
  }

  int poll(const Inputs &in, bool advance) {
    if (!active()) return 0;
    Record why = Record::CLEAR;
    if (!in.heat_mode || in.target_c != target_) why = Record::MODE_CHANGE;
    else if (!in.sensors_ok) why = Record::INPUT_LOST;
    else if (!in.board_fresh) why = Record::STATUS_LOST;
    else if (in.fault) why = Record::BOARD_FAULT;
    else if (in.competing || in.cool_actual != 0 || (first_sample_ && !in.idle())) why = Record::COMPETING;
    else if (in.blocked(0)) why = Record::LIMIT;
    else if (in.now - started_ >= MAX_RUN_MS) why = Record::TIMEOUT;
    const bool confirmed = in.board_seq != phase_seq_ &&
        (output_ ? in.heat_actual > 0 && in.heat_requested == output_ * 2 : in.idle());
    if (!confirmed && in.now - phase_since_ >= CONFIRM_MS && why == Record::CLEAR) why = Record::NO_RESPONSE;
    if (why != Record::CLEAR) { stop(why); return 0; }
    // A newly delivered crossing can turn the relay OFF immediately, but can
    // never keep it on past a clamp or start it between regular passes.
    const bool must_reduce = in.blocked(output_);
    const bool new_sample = in.sample_seq != sample_seq_ && (confirmed || first_sample_);
    if (must_reduce && !new_sample) { stop(Record::LIMIT); return 0; }
    if ((!advance && !must_reduce) || !new_sample) return output_;

    sample_seq_ = in.sample_seq;
    first_sample_ = false;
    const auto result = tuner_->update(target_, (in.hallway_f - 32.0f) * (5.0f / 9.0f));
    if (result.result_params) {
      const auto &g = *result.result_params;
      const bool valid = std::isfinite(g.kp) && std::isfinite(g.ki) && std::isfinite(g.kd) &&
                         g.kp > 0 && g.ki > 0 && g.kd >= 0;
      if (valid) {
        proposal_ = Proposal{g.kp, g.ki, g.kd};
        ESP_LOGI(TAG, "Review-only proposal: Kp=%.8g Ki=%.8g Kd=%.8g", g.kp, g.ki, g.kd);
      }
      stop(valid ? Record::RESULT : Record::INVALID_RESULT);
      return 0;
    }
    if (!std::isfinite(result.output) || (result.output != 0 && result.output != RELAY_PCT / 100.0f)) {
      stop(Record::INVALID_RESULT);
      return 0;
    }
    const int next = result.output > 0 ? RELAY_PCT : 0;
    if (in.blocked(next)) { stop(Record::LIMIT); return 0; }
    if (next != output_) {
      phase_seq_ = in.board_seq;
      phase_since_ = in.now;
      output_ = next;
    }
    return output_;
  }

 private:
  bool write(Record value) {
    const auto raw = static_cast<uint8_t>(value);
    uint8_t verify = 255;
    return ready_ && pref_.save(&raw) && esphome::global_preferences->sync() &&
           pref_.load(&verify) && verify == raw;
  }
  esphome::ESPPreferenceObject pref_;
  std::optional<esphome::pid::PIDAutotuner> tuner_;
  std::optional<Proposal> proposal_;
  bool ready_{false}, locked_{false}, recovery_{false}, zero_requested_{false}, first_sample_{true};
  uint32_t started_{0}, phase_seq_{0}, phase_since_{0}, sample_seq_{0}, recovery_seq_{0};
  float target_{0};
  int output_{0};
};

inline Trial &session() {
  static Trial trial;
  return trial;
}

}  // namespace manual_autotune
