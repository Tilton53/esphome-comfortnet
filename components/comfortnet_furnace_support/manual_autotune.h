#pragma once

#include "esphome/components/pid/pid_autotuner.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#include "supply_heat_guard.h"

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <optional>

namespace manual_autotune {

constexpr uint32_t RECORD_KEY = 0x6b491972U;
constexpr uint32_t MAX_RUN_MS = 20 * 60 * 1000;
constexpr uint32_t CONFIRM_MS = 35000;
constexpr int RELAY_PCT = 10;
constexpr const char *TAG = "pid_trial";
constexpr uint32_t HALLWAY_MAX_AGE_MS = 60000;
constexpr uint32_t RETURN_MAX_AGE_MS = 35000;
constexpr uint32_t BOARD_MAX_AGE_MS = 25000;

enum class StartGate {
  NONE, NOT_COMMISSIONED, ACTIVE, REBOOT_LOCK, RECOVERY, NOT_PRIMARY, PRIMARY_CONFLICT, MODE_TARGET,
  API_DISCONNECTED, PREFERENCES, MARKER_WRITE,
  PROCESS, AUTHORITY, BOARD_STATUS, BOARD_FAULT, COMPETING, BOARD_BUSY, LOCAL_BUSY, SUPPLY, NEAR_TARGET
};

inline bool retryable(StartGate gate) {
  switch (gate) {
    case StartGate::PROCESS: case StartGate::AUTHORITY: case StartGate::BOARD_STATUS:
    case StartGate::BOARD_FAULT: case StartGate::COMPETING: case StartGate::BOARD_BUSY:
    case StartGate::LOCAL_BUSY: case StartGate::SUPPLY: case StartGate::NEAR_TARGET: return true;
    default: return false;
  }
}

// RAM-only operator intent. Use unsigned elapsed time across millis() rollover.
class StartWindow {
 public:
  static constexpr uint32_t PERIOD_MS = 30000;
  static constexpr uint32_t WINDOW_MS = 300000;
  static constexpr unsigned MAX_ATTEMPTS = WINDOW_MS / PERIOD_MS + 1;
  enum class Next { WAIT, ATTEMPT, EXPIRED };

  bool request(uint32_t now, float target) {
    if (pending_) return false;
    pending_ = true;
    pressed_ = now;
    target_ = target;
    next_ms_ = 0;
    attempts_ = 0;
    return true;
  }

  bool pending() const { return pending_; }
  unsigned attempts() const { return attempts_; }
  uint32_t delay_until_next(uint32_t now) const {
    const uint32_t elapsed = now - pressed_;
    return elapsed < next_ms_ ? next_ms_ - elapsed : 0;
  }
  bool matches(bool pid_heat, float target) const { return pid_heat && target == target_; }
  bool cancel() {
    const bool was_pending = pending_;
    pending_ = false;
    return was_pending;
  }

  Next poll(uint32_t now) {
    if (!pending_) return Next::WAIT;
    const uint32_t elapsed = now - pressed_;
    if (elapsed > WINDOW_MS) {
      cancel();
      return Next::EXPIRED;
    }
    if (elapsed < next_ms_) return Next::WAIT;
    // Skip missed slots, never catch up with a burst or extend the deadline.
    next_ms_ = (elapsed / PERIOD_MS + 1) * PERIOD_MS;
    ++attempts_;
    return Next::ATTEMPT;
  }

  void finish_attempt(StartGate gate) {
    if (!retryable(gate) || next_ms_ > WINDOW_MS) cancel();
  }

 private:
  bool pending_{false};
  uint32_t pressed_{0}, next_ms_{0};
  unsigned attempts_{0};
  float target_{0};
};

inline StartWindow &start_window() {
  static StartWindow window;
  return window;
}

struct Reading {
  bool seen, valid;
  uint32_t age;
  float value;
  bool fresh(uint32_t max_age) const { return seen && valid && age < max_age && std::isfinite(value); }

  bool describe(char *out, size_t len, const char *label, uint32_t max_age) const {
    if (!seen) std::snprintf(out, len, "%s absent (no delivery)", label);
    else if (!valid) std::snprintf(out, len, "%s invalid (last delivery)", label);
    else if (age >= max_age)
      std::snprintf(out, len, "%s stale (%.1f s; must be < %u s)", label, age / 1000.0,
                    static_cast<unsigned>(max_age / 1000));
    else if (!std::isfinite(value)) std::snprintf(out, len, "%s invalid (temperature unavailable)", label);
    else return false;
    return true;
  }
};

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
  bool api_connected{true}, primary_configured{true}, primary_authority{true}, primary_conflict{false};

  bool idle() const { return board_fresh && heat_actual == 0 && cool_actual == 0 && heat_requested == 0; }
  float target_f() const { return target_c * (9.0f / 5.0f) + 32.0f; }
  float relay_cutoff_f() const { return target_f() - 0.2f; }
  bool blocked(int output) const {
    return !supply_ok || hallway_f >= target_f() + 0.3f ||
           (output > 0 && output < 15 && hallway_f >= relay_cutoff_f());
  }
};

struct StartDetails {
  Reading hallway, return_air;
  float delta_limit_f;
  unsigned closed_dampers;  // Bits 0–3 correspond to zone_1_damper … zone_4_damper.
  supply_heat_guard::Status supply;
  bool board_valid;
  uint32_t board_age;
  const char *override_mode, *climate_mode;
  float min_target, max_target;
  bool dry_queued;

  float delta_f() const { return std::fabs(hallway.value - return_air.value); }
  bool process_ready(bool connected) const {
    return connected && hallway.fresh(HALLWAY_MAX_AGE_MS) && return_air.fresh(RETURN_MAX_AGE_MS) &&
           delta_f() <= delta_limit_f && !closed_dampers;
  }

  void describe(StartGate gate, const Inputs &in, char *out, size_t len) const {
    const char *message = "";
    switch (gate) {
      case StartGate::NONE: message = "Manual HEAT trial armed; baseline gains unchanged"; break;
      case StartGate::NOT_COMMISSIONED: message = "Fixed-open HEAT trial not commissioned"; break;
      case StartGate::ACTIVE: message = "A PID trial is already active"; break;
      case StartGate::REBOOT_LOCK: message = "PID trial locked; Restart ESP required"; break;
      case StartGate::RECOVERY: message = "Reboot recovery waiting for fresh board idle"; break;
      case StartGate::NOT_PRIMARY: message = "ComfortNet primary mode is not configured"; break;
      case StartGate::PRIMARY_CONFLICT: message = "Primary authority latched off: another coordinator detected"; break;
      case StartGate::MODE_TARGET:
        std::snprintf(out, len, "Need PID HEAT and valid target: override=%s, mode=%s, target=%.2f C (%.2f..%.2f C)",
                      override_mode, climate_mode, in.target_c, min_target, max_target);
        return;
      case StartGate::API_DISCONNECTED: message = "Home Assistant/API disconnected"; break;
      case StartGate::PREFERENCES: message = "Trial preferences unavailable"; break;
      case StartGate::MARKER_WRITE: message = "Could not save, sync or verify trial interruption marker"; break;
      case StartGate::PROCESS:
        if (hallway.describe(out, len, "HA hallway", HALLWAY_MAX_AGE_MS) ||
            return_air.describe(out, len, "Dallas return", RETURN_MAX_AGE_MS)) return;
        if (!(delta_f() <= delta_limit_f)) {
          std::snprintf(out, len, "Hallway/return disagreement: delta %.2f °F, limit %.2f °F%s", delta_f(), delta_limit_f,
                        std::isnan(delta_limit_f) ? " (invalid limit)" : "");
          return;
        }
        std::snprintf(out, len, "Closed damper placeholders (not position proof):%s%s%s%s",
                      closed_dampers & 1 ? " zone_1_damper" : "", closed_dampers & 2 ? " zone_2_damper" : "",
                      closed_dampers & 4 ? " zone_3_damper" : "", closed_dampers & 8 ? " zone_4_damper" : "");
        return;
      case StartGate::AUTHORITY: message = "ComfortNet primary authority not active"; break;
      case StartGate::BOARD_STATUS:
        if (!board_valid) message = "No valid primary furnace board status";
        else {
          std::snprintf(out, len, "Board status stale (%.1f s; must be < %u s)", board_age / 1000.0,
                        static_cast<unsigned>(BOARD_MAX_AGE_MS / 1000));
          return;
        }
        break;
      case StartGate::BOARD_FAULT: message = "Furnace board status reports a fault"; break;
      case StartGate::COMPETING: message = "Furnace board reports competing demand or actual"; break;
      case StartGate::BOARD_BUSY:
        std::snprintf(out, len, "Board not idle (raw heat actual/request=%u/%u, cool actual=%u)",
                      unsigned(in.heat_actual), unsigned(in.heat_requested), unsigned(in.cool_actual));
        return;
      case StartGate::LOCAL_BUSY:
        message = dry_queued ? "Local Dry demand queued" : "Last normal supervisor request not confirmed idle";
        break;
      case StartGate::SUPPLY:
        std::snprintf(out, len, "Dallas supply guard: %s", supply_heat_guard::reason(supply));
        return;
      case StartGate::NEAR_TARGET:
        std::snprintf(out, len, "Near target: hallway %.2f °F, trial cutoff %.2f °F (target %.2f °F)",
                      in.hallway_f, in.relay_cutoff_f(), in.target_f());
        return;
    }
    std::snprintf(out, len, "%s", message);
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

  StartGate start(const Inputs &in, bool commissioned) {
    if (!commissioned) return StartGate::NOT_COMMISSIONED;
    if (active()) return StartGate::ACTIVE;
    if (locked_) return StartGate::REBOOT_LOCK;
    if (recovery_) return StartGate::RECOVERY;
    if (!in.primary_configured) return StartGate::NOT_PRIMARY;
    if (in.primary_conflict) return StartGate::PRIMARY_CONFLICT;
    if (!in.heat_mode || !std::isfinite(in.target_c)) return StartGate::MODE_TARGET;
    if (!ready_) return StartGate::PREFERENCES;
    if (!in.api_connected) return StartGate::API_DISCONNECTED;
    if (!in.sensors_ok) return StartGate::PROCESS;
    if (!in.primary_authority) return StartGate::AUTHORITY;
    if (!in.board_fresh) return StartGate::BOARD_STATUS;
    if (in.fault) return StartGate::BOARD_FAULT;
    if (in.competing) return StartGate::COMPETING;
    if (!in.idle()) return StartGate::BOARD_BUSY;
    if (!in.local_idle) return StartGate::LOCAL_BUSY;
    if (!in.supply_ok) return StartGate::SUPPLY;
    if (in.blocked(RELAY_PCT)) return StartGate::NEAR_TARGET;
    if (!write(Record::RUNNING)) return StartGate::MARKER_WRITE;
    tuner_.emplace();
    tuner_->set_noiseband(0.05f);
    tuner_->set_output_positive(RELAY_PCT / 100.0f);
    tuner_->set_output_negative(0.0f);
    target_ = in.target_c;
    started_ = in.now;
    phase_seq_ = in.board_seq;
    phase_since_ = in.now;
    sample_seq_ = in.sample_seq - 1;
    return StartGate::NONE;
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
