#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <limits>
#include <string>

#include "../components/comfortnet_furnace_support/hallway_fallback.h"

namespace {

constexpr uint32_t MAX_AGE = hallway_fallback::RETURN_MAX_AGE_MS;

float celsius(float fahrenheit) {
  return (fahrenheit - 32.0f) * (5.0f / 9.0f);
}

std::string read_file(const std::string &path) {
  std::ifstream file(path);
  assert(file.is_open());
  return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

bool contains(const std::string &haystack, const std::string &needle) {
  return haystack.find(needle) != std::string::npos;
}

// ---------------------------------------------------------------------------
// Minimal simulation of the wiring contract implemented in YAML. It mirrors
// the publisher's source selection, deadband application, demand clearing, and
// the supervisor's independent recheck, so the outage/recovery sequencing is
// covered end to end without ESPHome.
// ---------------------------------------------------------------------------
struct Sim {
  // Genuine inputs.
  float hallway_f = std::numeric_limits<float>::quiet_NaN();
  bool hallway_valid = false;
  float return_c = std::numeric_limits<float>::quiet_NaN();
  bool return_valid = false;
  uint32_t return_at = 0;
  uint32_t now = 0;

  // Fallback memory and published state.
  hallway_fallback::State state;
  hallway_fallback::Source source = hallway_fallback::Source::UNKNOWN;
  bool fallback_active = false;

  // Controller state.
  float pid_heat_demand = 0.6f;   // Stale demand from the prior source.
  float pid_cool_demand = 0.2f;
  bool integral_reset_called = false;
  float deadband_low = -0.05f;    // Nominal configured thresholds.
  float deadband_high = 0.1f;
  bool demand_commands = false;   // Records whether a control path may command.
  bool thermostat_control_allowed = true;

  hallway_fallback::Config cfg{-0.05f, 0.1f, 0.15f};

  // Publisher lambda from duct_and_thermostat_sensors.yaml.
  float publish() {
    const float return_f = return_c * (9.0f / 5.0f) + 32.0f;
    hallway_fallback::Source selected = hallway_fallback::Source::UNAVAILABLE;
    float selected_f = std::numeric_limits<float>::quiet_NaN();
    if (std::isfinite(hallway_f) && std::isfinite(return_f) &&
        std::fabs(hallway_f - return_f) <= 5.0f) {  // max_hallway_return_delta_f
      selected = hallway_fallback::Source::GENUINE;
      selected_f = hallway_f;
    } else if (!std::isfinite(hallway_f)) {
      float estimated_f = std::numeric_limits<float>::quiet_NaN();
      if (state.estimated_hallway_f(return_f, now - return_at, &estimated_f)) {
        selected = hallway_fallback::Source::FALLBACK;
        selected_f = estimated_f;
      }
    }
    if (selected != source) {
      source = selected;
      fallback_active = (selected == hallway_fallback::Source::FALLBACK);
      integral_reset_called = true;
      pid_heat_demand = 0.0f;
      pid_cool_demand = 0.0f;
      apply_deadband();
    }
    apply_deadband();  // Re-assert before the temperature reaches the climate.
    if (selected == hallway_fallback::Source::UNAVAILABLE) return std::numeric_limits<float>::quiet_NaN();
    return celsius(selected_f);
  }

  void apply_deadband() {
    if (!cfg.valid()) return;
    deadband_low = cfg.effective_low(source == hallway_fallback::Source::FALLBACK);
    deadband_high = cfg.effective_high(source == hallway_fallback::Source::FALLBACK);
  }

  // Supervisor independent recheck from supervisor.yaml.
  bool supervisor_recheck() {
    const bool return_fresh = return_valid && std::isfinite(return_c) &&
        now - return_at < MAX_AGE;
    float estimate = std::numeric_limits<float>::quiet_NaN();
    const bool estimated_fallback = return_fresh && state.estimated_hallway_f(
        return_c * (9.0f / 5.0f) + 32.0f, now - return_at, &estimate);
    const bool fallback_accepted = estimated_fallback &&
        source == hallway_fallback::Source::FALLBACK;
    if (fallback_accepted != fallback_active) {
      fallback_active = fallback_accepted;
      integral_reset_called = true;
      pid_heat_demand = 0.0f;
      pid_cool_demand = 0.0f;
    }
    return fallback_accepted;
  }

  // Narrow central-PID branch from supervisor.yaml.
  bool pid_fallback_demand(bool pid_mode, bool heating) const {
    if (!pid_mode || !heating || !return_valid || !std::isfinite(return_c)) return false;
    if (source != hallway_fallback::Source::FALLBACK) return false;
    const float return_f = return_c * (9.0f / 5.0f) + 32.0f;
    float estimate = std::numeric_limits<float>::quiet_NaN();
    const bool fresh = return_valid && std::isfinite(return_c) && now - return_at < MAX_AGE;
    if (!fresh || !state.estimated_hallway_f(return_f, now - return_at, &estimate)) return false;
    return std::fabs(estimate - return_f) <= 5.0f;
  }
};

}  // namespace

int main() {
  // --- Header state semantics ---
  hallway_fallback::State state;
  hallway_fallback::Config cfg{-0.05f, 0.1f, 0.15f};
  float estimate = hallway_fallback::kNan;

  // Fail closed before any genuine paired hallway/return observation exists.
  assert(!state.estimated_hallway_f(20.0f, 0, &estimate));
  assert(!std::isfinite(estimate));

  // Capture only a finite pair within the configured mismatch gate.
  assert(!state.capture_pair(70.0f, 20.0f, 5.0f));
  assert(!std::isfinite(state.last_paired_offset_f));
  assert(state.capture_pair(70.0f, 20.0f, 55.0f));
  assert(state.last_paired_offset_f == 50.0f);

  // A fresh valid return plus the last genuine offset is usable after expiry.
  assert(state.estimated_hallway_f(21.0f, 0, &estimate));
  assert(std::fabs(estimate - 71.0f) < 0.0001f);

  // Unavailable or stale return fails closed without destroying the offset.
  assert(!state.estimated_hallway_f(hallway_fallback::kNan, 0, &estimate));
  assert(!std::isfinite(estimate));
  assert(!state.estimated_hallway_f(21.0f, MAX_AGE, &estimate));
  assert(!std::isfinite(estimate));
  assert(state.estimated_hallway_f(21.0f, MAX_AGE - 1, &estimate));
  assert(std::fabs(estimate - 71.0f) < 0.0001f);

  // Invalid hallway or mismatching return cannot contaminate the paired offset.
  assert(!state.capture_pair(hallway_fallback::kNan, 21.0f, 55.0f));
  assert(!state.capture_pair(70.0f, hallway_fallback::kNan, 55.0f));
  assert(!state.capture_pair(80.0f, 21.0f, 55.0f));
  assert(state.capture_pair(72.0f, 22.0f, 55.0f));
  assert(std::fabs(state.last_paired_offset_f - 50.0f) < 0.0001f);

  // Exact nominal thresholds remain unchanged while fallback is inactive.
  assert(cfg.valid());
  assert(std::fabs(cfg.effective_low(false) - (-0.05f)) < 0.0001f);
  assert(std::fabs(cfg.effective_high(false) - 0.1f) < 0.0001f);

  // Conservative widening applies only to the fallback transition.
  assert(std::fabs(cfg.effective_low(true) - (-0.20f)) < 0.0001f);
  assert(std::fabs(cfg.effective_high(true) - 0.25f) < 0.0001f);

  // Invalid configuration is rejected and cannot create an inverted band.
  const hallway_fallback::Config bad{-0.05f, 0.1f, -1.0f};
  assert(!bad.valid());

  // --- Outage/recovery sequencing ---
  Sim sim;
  sim.now = 1000;
  sim.hallway_f = 70.0f;
  sim.hallway_valid = true;
  sim.return_c = 21.0f;  // 69.8 F, within the 5 F gate.
  sim.return_valid = true;
  sim.return_at = 950;
  sim.state.capture_pair(70.0f, 69.8f, 5.0f);
  assert(std::fabs(sim.publish() - celsius(70.0f)) < 0.0001f);
  assert(sim.source == hallway_fallback::Source::GENUINE && !sim.fallback_active);
  // The first publish transitions from UNKNOWN, so the integral is reset once
  // and stale demand is cleared before any control may use the new source.
  assert(sim.integral_reset_called);
  assert(sim.pid_heat_demand == 0.0f && sim.pid_cool_demand == 0.0f);
  assert(std::fabs(sim.deadband_low - (-0.05f)) < 0.0001f);

  // Genuine hallway expires (HA outage). Buffer goes NAN; no demand may be
  // commanded from the stale prior-source demand until the source transition.
  sim.hallway_f = std::numeric_limits<float>::quiet_NaN();
  sim.hallway_valid = false;
  float published = sim.publish();
  assert(std::isfinite(published));  // Fallback estimate is publishable.
  assert(sim.source == hallway_fallback::Source::FALLBACK && sim.fallback_active);
  assert(sim.integral_reset_called);
  assert(sim.pid_heat_demand == 0.0f && sim.pid_cool_demand == 0.0f);
  assert(std::fabs(sim.deadband_low - (-0.20f)) < 0.0001f);
  assert(std::fabs(sim.deadband_high - 0.25f) < 0.0001f);
  assert(sim.pid_fallback_demand(true, true));

  // Supervisor accepts only the matched published fallback while fresh.
  sim.now = 1500;
  assert(sim.supervisor_recheck());
  assert(sim.fallback_active);

  // Stale return invalidates the fallback even before the next publication.
  sim.now = 1000 + MAX_AGE;
  assert(!sim.supervisor_recheck());
  assert(!sim.fallback_active);
  assert(sim.pid_heat_demand == 0.0f && sim.pid_cool_demand == 0.0f);
  assert(std::fabs(sim.deadband_low - (-0.20f)) < 0.0001f);  // Published source unchanged.

  // Recovery: genuine hallway returns within the gate.
  sim.hallway_f = 70.5f;
  sim.hallway_valid = true;
  sim.return_c = 21.0f;
  sim.return_valid = true;
  sim.return_at = sim.now;
  published = sim.publish();
  assert(std::fabs(published - celsius(70.5f)) < 0.0001f);
  assert(sim.source == hallway_fallback::Source::GENUINE && !sim.fallback_active);
  assert(std::fabs(sim.deadband_low - (-0.05f)) < 0.0001f);
  assert(std::fabs(sim.deadband_high - 0.1f) < 0.0001f);
  assert(!sim.pid_fallback_demand(true, true));  // Narrow branch closed.
  assert(sim.supervisor_recheck() == false);

  // No source at all: publish NAN and keep every demand path suppressed.
  sim.hallway_f = std::numeric_limits<float>::quiet_NaN();
  sim.hallway_valid = false;
  sim.return_c = std::numeric_limits<float>::quiet_NaN();
  sim.return_valid = false;
  assert(std::isnan(sim.publish()));
  assert(sim.source == hallway_fallback::Source::UNAVAILABLE);
  assert(!sim.pid_fallback_demand(true, true));

  // --- Source assertions over the exact current YAML ---
  const std::string sensors = read_file("packages/furnace_site/duct_and_thermostat_sensors.yaml");
  const std::string supervisor = read_file("packages/furnace_site/supervisor.yaml");
  const std::string climate_yaml = read_file("packages/furnace_site/pid_climate.yaml");
  const std::string hallway_inputs = read_file("packages/furnace_site/hallway_inputs.yaml");

  // The publisher owns source selection, deadband, and demand clearing; the
  // climate on_control hook must not contain any fallback code. The climate
  // globals may still declare the source type, so scope the check to the
  // on_control section only.
  assert(contains(sensors, "hallway_fallback::Source"));
  assert(contains(sensors, "set_deadband_thresholds"));
  assert(contains(sensors, "reset_integral_term"));
  assert(contains(sensors, "pid_heat_demand) = 0.0f"));
  assert(contains(sensors, "capture_pair"));
  const auto on_control = climate_yaml.substr(climate_yaml.find("on_control:"));
  const auto on_control_body = on_control.substr(0, on_control.find("on_state:"));
  assert(!contains(on_control_body, "hallway_fallback"));
  assert(!contains(on_control_body, "set_deadband_thresholds"));
  assert(!contains(on_control_body, "estimated_hallway_f"));
  assert(contains(on_control_body, "x.get_mode()"));
  assert(contains(on_control_body, "x.get_target_temperature()"));

  // Pair capture requires the trial hallway validity flag; invalid deliveries
  // refresh the timestamp but never the offset.
  assert(contains(sensors, "id(trial_hallway_valid)"));
  assert(contains(hallway_inputs, "id(trial_hallway_valid) = std::isfinite(x)"));
  assert(contains(hallway_inputs, "id(trial_hallway_at) = millis()"));
  assert(contains(hallway_inputs, "capture_pair"));

  // Supervisor rechecks freshness and matches the published source; genuine
  // sensors_agree is preserved for room/damper/Dry/manual/diagnostic paths,
  // and the narrow branch only feeds the central PID demand.
  assert(contains(supervisor, "return_fresh"));
  assert(contains(supervisor, "hallway_fallback::Source::FALLBACK"));
  assert(contains(supervisor, "pid_fallback_demand"));
  assert(contains(supervisor, "genuine_sensors_available"));
  assert(contains(supervisor, "const bool sensors_agree = genuine_sensors_available"));
  assert(contains(supervisor, "dry_mode && sensors_agree"));

  // Final supervisor contract: fallback_accepted gating, genuine recovery,
  // central-only zone call guard, and fan behavior with room_call_blocked_by_hallway.
  assert(contains(supervisor, "fallback_accepted"));
  assert(contains(supervisor, "genuine_hallway_buffered"));
  assert(contains(supervisor, "effective_sensors_agree"));
  assert(contains(supervisor, "central_only_zone_call"));
  assert(contains(supervisor, "room_call_blocked_by_hallway"));
  // Fan behavior uses central_only_zone_call and room_call_blocked_by_hallway
  // instead of the old zone_call pattern.
  assert(contains(supervisor, "(heating || cooling) && central_only_zone_call && (!sensors_agree || room_call_blocked_by_hallway)"));
  // The old effective_hallway_f pattern from hallway_fallback_active must not exist.
  assert(!contains(supervisor, "effective_hallway_f = id(hallway_fallback_active) ?"));

  std::puts("hallway fallback: PASS");
  return 0;
}