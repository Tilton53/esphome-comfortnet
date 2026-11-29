#pragma once

#include "esphome/components/pid/pid_climate.h"
#include "esphome/core/preferences.h"
#include "supply_heat_guard.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string_view>
#include <thread>

namespace autotune_host {

using namespace esphome;
enum class Mode { NONE, HEAT, COOL };
enum class Stop { NONE, BUS, DAMPER, STALE, INVALID, SUPPLY, NEAR_TARGET, TIMEOUT, CANCEL, OUTPUT };
constexpr float TARGET = 20.0f;
constexpr float CEILING = 60.0f;
constexpr uint32_t SENSOR_MAX_AGE = 35000;
constexpr uint32_t TIMEOUT = 120000;

void require(bool ok, const char *check) {
  if (ok) return;
  std::fprintf(stderr, "FAIL: %s\n", check);
  std::exit(1);
}

struct Supervisor {
  Mode mode{Mode::NONE};
  Stop stopped{Stop::NONE};
  bool armed{false}, bus{false}, seen{false};
  std::array<bool, 4> open{};
  uint32_t now{0}, delivered_at{0}, started_at{0};
  float temperature{NAN}, sink{0}, raw{0};
  supply_heat_guard::Probe supply;

  Stop check(Mode selected) {
    if (!bus) return Stop::BUS;
    for (bool proved : open)
      if (!proved) return Stop::DAMPER;
    if (!seen || now - delivered_at >= SENSOR_MAX_AGE) return Stop::STALE;
    if (!std::isfinite(temperature)) return Stop::INVALID;
    // In the heat fixture, even supply derating aborts rather than reshaping the relay.
    if (selected == Mode::HEAT && supply.status(now, CEILING) != supply_heat_guard::Status::OK)
      return Stop::SUPPLY;
    return Stop::NONE;
  }

  bool start(Mode selected) {
    if (selected == Mode::NONE || armed || stopped != Stop::NONE || check(selected) != Stop::NONE)
      return false;
    mode = selected;
    started_at = now;
    armed = true;
    return true;
  }

  void abort(Stop why) {
    if (!armed) return;
    armed = false;
    sink = 0;
    stopped = why;
  }

  void poll() {
    if (!armed) return;
    if (const auto fault = check(mode); fault != Stop::NONE) abort(fault);
    else if (now - started_at >= TIMEOUT) abort(Stop::TIMEOUT);
  }

  void write(Mode source, float level) {
    raw = level;
    poll();
    if (!armed) return;
    if (!std::isfinite(level) || level < 0 || level > 1 || (level > 0 && source != mode)) {
      abort(Stop::OUTPUT);
      return;
    }
    if (source != mode) return;
    // Mirror supervisor setpoint cutoffs with no room call. Abort instead of
    // attempting to drive through either cutoff for a cleaner oscillation.
    const auto percent = static_cast<int>(std::round(level * 100.0f));
    const float toward_target_f = (temperature - TARGET) * 1.8f * (mode == Mode::HEAT ? 1 : -1);
    if (percent > 0 && (toward_target_f >= 0.3f || (percent < 15 && toward_target_f >= -0.2f))) {
      abort(Stop::NEAR_TARGET);
      return;
    }
    sink = level;
  }
};

Supervisor supervisor;  // Test program only; its entire sink is an in-memory float.

void write(Mode mode, float value) { supervisor.write(mode, value); }

bool baseline(pid::PIDClimate &pid) {
  return pid.get_kp() == 0.4f && pid.get_ki() == 0.00015f && pid.get_kd() == 0.0f;
}

void restore(pid::PIDClimate &pid) {
  pid.set_kp(0.4f);
  pid.set_ki(0.00015f);
  pid.set_kd(0.0f);
  pid.reset_integral_term();
  require(baseline(pid), "baseline getter readback");
}

void manual_start_window() {
  using namespace manual_autotune;
  using Next = StartWindow::Next;
  StartWindow window;
  constexpr uint32_t press = UINT32_MAX - 15000;
  require(window.poll(press) == Next::WAIT && window.request(press, 20), "boot has no request; explicit press");
  for (unsigned slot = 0; slot < StartWindow::MAX_ATTEMPTS; ++slot) {
    const uint32_t now = press + slot * StartWindow::PERIOD_MS;
    if (slot != 0)
      require(window.poll(now - 1) == Next::WAIT && window.delay_until_next(now - 1) == 1, "no early retry");
    require(window.poll(now) == Next::ATTEMPT && window.attempts() == slot + 1, "absolute slot across rollover");
    window.finish_attempt(StartGate::NEAR_TARGET);
    require(window.poll(now) == Next::WAIT, "one attempt per slot");
    if (slot == 0) require(!window.request(now + 10000, 23) && window.matches(true, 20), "duplicate cannot extend or retarget");
  }
  require(!window.pending(), "eleventh rejection closes window");
  require(window.request(press, 20) && window.poll(press) == Next::ATTEMPT, "new deliberate press");
  window.finish_attempt(StartGate::PROCESS);
  require(window.poll(press + 63000) == Next::ATTEMPT && window.attempts() == 2, "skip missed slots");
  window.finish_attempt(StartGate::SUPPLY);
  require(window.poll(press + 63001) == Next::WAIT, "no catch-up burst");
  require(window.poll(press + 300001) == Next::EXPIRED && window.poll(press + 330000) == Next::WAIT,
          "final slot missed: no late start");
  require(window.request(press, 20) && window.poll(press) == Next::ATTEMPT, "start cancellation case");
  window.finish_attempt(StartGate::BOARD_BUSY);
  require(!window.matches(false, 20) && !window.matches(true, 21) && window.matches(true, 20), "mode/target capture");
  require(window.cancel() && !window.cancel() && window.poll(press + 30000) == Next::WAIT, "cancellation survives reconnect or restored settings");
  for (auto gate : {StartGate::NONE, StartGate::NOT_COMMISSIONED, StartGate::ACTIVE, StartGate::RECOVERY,
                    StartGate::REBOOT_LOCK, StartGate::NOT_PRIMARY, StartGate::PRIMARY_CONFLICT, StartGate::MODE_TARGET,
                    StartGate::API_DISCONNECTED, StartGate::PREFERENCES, StartGate::MARKER_WRITE}) {
    require(window.request(press, 20) && window.poll(press) == Next::ATTEMPT, "new intent for terminal outcome");
    window.finish_attempt(gate);
    require(!window.pending() && window.poll(press + 30000) == Next::WAIT, "success or terminal gate never retries");
  }
}

void manual_start_diagnostics() {
  using namespace manual_autotune;
  using Status = supply_heat_guard::Status;
  const StartDetails good{{true, true, 0, 65}, {true, true, 0, 64}, 5, 0, Status::OK, true, 0,
                          "PID", "HEAT", 10, 32, false};
  auto checks = good;
  Inputs in{100, 1, 1, true, true, true, true, false, false, true, 20, 67.8f, 0, 0, 0};
  const auto expect = [&](StartGate gate, std::string_view text) {
    char message[144];
    checks.describe(gate, in, message, sizeof(message));
    require(std::string_view(message).find(text) != std::string_view::npos, message);
  };
  const auto process = [&](std::string_view text) {
    require(!checks.process_ready(true), "process rejection preserves gate");
    expect(StartGate::PROCESS, text);
    checks = good;
  };
  require(good.process_ready(true) && !good.process_ready(false), "existing API/sensor gate");
  checks.hallway.seen = false; process("HA hallway absent");
  checks.hallway.valid = false; process("HA hallway invalid");
  checks.hallway.age = 59999; require(checks.process_ready(true), "hallway below freshness limit");
  checks.hallway.age = 60000; process("HA hallway stale (60.0 s; must be < 60 s)");
  checks.return_air.seen = false; process("Dallas return absent");
  checks.return_air.value = NAN; process("Dallas return invalid");
  checks.return_air.age = 34999; require(checks.process_ready(true), "return below freshness limit");
  checks.return_air.age = 35000; process("Dallas return stale (35.0 s; must be < 35 s)");
  checks.return_air.value = 60; require(checks.process_ready(true), "exact delta passes");
  checks.return_air.value = 59; process("delta 6.00 °F, limit 5.00 °F");
  checks.delta_limit_f = NAN; process("invalid limit");
  checks.closed_dampers = 15; process("(not position proof): zone_1_damper zone_2_damper zone_3_damper zone_4_damper");
  for (auto supply : {Status::MISSING, Status::INVALID, Status::STALE, Status::INVALID_CEILING, Status::LIMIT, Status::DERATING}) {
    checks.supply = supply;
    expect(StartGate::SUPPLY, std::string("Dallas supply guard: ") + supply_heat_guard::reason(supply));
  }
  expect(StartGate::NEAR_TARGET, "hallway 67.80 °F, trial cutoff 67.80 °F");
  expect(StartGate::MODE_TARGET, "override=PID, mode=HEAT, target=20.00 C (10.00..32.00 C)");
  expect(StartGate::API_DISCONNECTED, "Home Assistant/API disconnected");
  expect(StartGate::AUTHORITY, "primary authority not active");
  checks.board_valid = false; expect(StartGate::BOARD_STATUS, "No valid primary furnace board status");
  checks.board_valid = true; checks.board_age = 25000; expect(StartGate::BOARD_STATUS, "25.0 s; must be < 25 s");
  expect(StartGate::BOARD_FAULT, "reports a fault");
  expect(StartGate::COMPETING, "competing demand or actual");
  expect(StartGate::BOARD_BUSY, "Board not idle");
  expect(StartGate::LOCAL_BUSY, "not confirmed idle");
  checks.dry_queued = true; expect(StartGate::LOCAL_BUSY, "Local Dry demand queued");
  expect(StartGate::REBOOT_LOCK, "Restart ESP required");
  expect(StartGate::PREFERENCES, "preferences unavailable");
  expect(StartGate::MARKER_WRITE, "save, sync or verify");
}

void manual(std::string_view test, pid::PIDClimate &heat, pid::PIDClimate &cool) {
  using namespace manual_autotune;
  if (test == "manual-start-window") return manual_start_window();
  if (test == "manual-start-diagnostics") return manual_start_diagnostics();
  auto marker = global_preferences->make_preference<uint8_t>(RECORD_KEY, true);
  const auto recorded = [&] {
    uint8_t raw = 0;
    marker.load(&raw);
    return static_cast<Record>(raw);
  };
  Trial trial;
  trial.boot();
  Inputs in{100, 1, 1, true, true, true, true, false, false, true, 20, 66, 0, 0, 0};
  require(baseline(heat) && baseline(cool) && !trial.active(), "boot disarmed at configured gains");
  if (test.starts_with("manual-recover-")) {
    const auto expected = test.ends_with("abort") ? Record::USER_STOP :
        (test.ends_with("shutdown") ? Record::GRACEFUL_REBOOT : Record::RUNNING);
    require(recorded() == expected && trial.owns_demands(), "persisted reason and recovery latch");
    require(trial.start(in, true) == StartGate::RECOVERY && trial.poll(in, true) == 0, "cannot start from boot recovery");
    trial.after_recovery_zero(in, true);
    trial.after_recovery_zero(in, true);
    require(trial.owns_demands(), "cached zero rejected");
    ++in.board_seq;
    in.board_fresh = false;
    trial.after_recovery_zero(in, true);
    require(trial.owns_demands(), "stale zero rejected");
    in.board_fresh = true;
    in.cool_actual = 1;
    trial.after_recovery_zero(in, true);
    require(trial.owns_demands(), "both channels must show stopped");
    ++in.board_seq;
    in.cool_actual = 0;
    trial.after_recovery_zero(in, true);
    require(!trial.owns_demands() && trial.poll(in, true) == 0 && recorded() == Record::CLEAR,
            "fresh board zero clears record without arming");
    return;
  }
  require(!trial.owns_demands() && trial.start(in, false) == StartGate::NOT_COMMISSIONED && recorded() == Record::CLEAR,
          "healthy default disabled without a write");
  const auto blocked = [&](Inputs bad, StartGate gate) {
    require(trial.start(bad, true) == gate && !trial.active() && recorded() == Record::CLEAR, "start gate refused without write");
  };
  Trial uninitialized;
  require(uninitialized.start(in, true) == StartGate::PREFERENCES, "no preferences: fail closed");
  auto bad = in;
  bad.heat_mode = false; blocked(bad, StartGate::MODE_TARGET);
  bad = in; bad.target_c = NAN; blocked(bad, StartGate::MODE_TARGET);
  bad = in; bad.primary_configured = false; blocked(bad, StartGate::NOT_PRIMARY);
  bad = in; bad.primary_conflict = true; blocked(bad, StartGate::PRIMARY_CONFLICT);
  bad = in; bad.api_connected = false; blocked(bad, StartGate::API_DISCONNECTED);
  bad = in; bad.primary_authority = false; blocked(bad, StartGate::AUTHORITY);
  bad = in; bad.board_fresh = false; blocked(bad, StartGate::BOARD_STATUS);
  bad = in; bad.heat_actual = 1; blocked(bad, StartGate::BOARD_BUSY);
  bad = in; bad.cool_actual = 1; blocked(bad, StartGate::BOARD_BUSY);
  bad = in; bad.heat_requested = 1; blocked(bad, StartGate::BOARD_BUSY);
  bad = in; bad.fault = true; blocked(bad, StartGate::BOARD_FAULT);
  bad = in; bad.competing = true; blocked(bad, StartGate::COMPETING);
  bad = in; bad.local_idle = false; blocked(bad, StartGate::LOCAL_BUSY);
  bad = in; bad.supply_ok = false; blocked(bad, StartGate::SUPPLY);
  bad = in; bad.hallway_f = in.relay_cutoff_f(); blocked(bad, StartGate::NEAR_TARGET);
  StartWindow window;
  require(window.request(in.now, in.target_c) && window.poll(in.now) == StartWindow::Next::ATTEMPT, "immediate preflight");
  bad = in; bad.sensors_ok = false;
  const auto rejected = trial.start(bad, true);
  window.finish_attempt(rejected);
  require(rejected == StartGate::PROCESS && window.pending() && !trial.owns_demands() && recorded() == Record::CLEAR,
          "waiting for data neither owns demand nor writes a marker");
  in.now += StartWindow::PERIOD_MS;
  require(window.poll(in.now) == StartWindow::Next::ATTEMPT, "retry with refreshed inputs");
  const auto started = trial.start(in, true);
  window.finish_attempt(started);
  require(started == StartGate::NONE && !window.pending() && recorded() == Record::RUNNING, "success consumes request before first command");
  require(trial.start(in, true) == StartGate::ACTIVE && trial.poll(in, false) == 0, "no duplicate or output before full pass");
  require(trial.poll(in, true) == RELAY_PCT, "standalone relay reaches capped output on supervisor pass");
  if (test == "manual-interrupt") return;
  if (test == "manual-crossing") {
    in.heat_requested = 20;
    in.heat_actual = 20;
    ++in.board_seq;
    ++in.sample_seq;
    in.hallway_f = 68.15f;
    require(trial.poll(in, false) == 0 && trial.active(), "confirmed crossing can drop relay immediately");
    ++in.board_seq;
    ++in.sample_seq;
    in.heat_requested = 0;
    in.heat_actual = 0;
    in.hallway_f = 67.5f;
    require(trial.poll(in, false) == 0 && trial.poll(in, true) == RELAY_PCT, "relay rises only on nominal pass");
    require(baseline(heat) && baseline(cool), "baseline unchanged across relay phases");
    return;
  }
  Record expected = Record::CLEAR;
  if (test == "manual-abort") { trial.stop(Record::USER_STOP); expected = Record::USER_STOP; }
  if (test == "manual-shutdown") { trial.shutdown(); expected = Record::GRACEFUL_REBOOT; }
  if (test == "manual-lost-bus") { in.board_fresh = false; expected = Record::STATUS_LOST; }
  if (test == "manual-mode") { in.heat_mode = false; expected = Record::MODE_CHANGE; }
  if (test == "manual-target") { in.target_c += 0.5f; expected = Record::MODE_CHANGE; }
  if (test == "manual-stale-input") { in.sensors_ok = false; expected = Record::INPUT_LOST; }
  if (test == "manual-fault") { in.fault = true; expected = Record::BOARD_FAULT; }
  if (test == "manual-competing") { in.cool_actual = 1; expected = Record::COMPETING; }
  if (test == "manual-supply") { in.supply_ok = false; expected = Record::LIMIT; }
  if (test == "manual-near-target") { in.hallway_f = 67.9f; expected = Record::LIMIT; }
  if (test == "manual-no-actual") { in.now += CONFIRM_MS; expected = Record::NO_RESPONSE; }
  if (test == "manual-timeout") {
    in.heat_actual = 20;
    in.heat_requested = 20;
    ++in.board_seq;
    in.now += MAX_RUN_MS;
    expected = Record::TIMEOUT;
  }
  require(expected != Record::CLEAR && trial.poll(in, false) == 0 && recorded() == expected,
          "fault forces zero and records reason even between full passes");
  require(!trial.active() && trial.owns_demands(), "normal PID stays locked until reboot");
  require(trial.start(in, true) == StartGate::REBOOT_LOCK && !window.pending(), "abort does not resurrect pending start");
  require(baseline(heat) && baseline(cool), "standalone tuner never alters main PID baseline");
}

void run(pid::PIDClimate &heat, pid::PIDClimate &cool, sensor::Sensor &heat_temp, sensor::Sensor &cool_temp) {
  const auto *env = std::getenv("AUTOTUNE_CASE");
  require(env != nullptr, "explicit case selection");
  const std::string_view test(env);
  if (test.starts_with("manual-")) {
    manual(test, heat, cool);
    std::printf("PASS %s\n", env);
    std::exit(0);
  }
  const bool heating = test != "cool-near-target";
  auto &pid = heating ? heat : cool;
  auto &sensor = heating ? heat_temp : cool_temp;
  auto &s = supervisor;
  const auto mode = heating ? Mode::HEAT : Mode::COOL;
  const auto native_mode = heating ? climate::CLIMATE_MODE_HEAT : climate::CLIMATE_MODE_COOL;
  auto set_mode = [&](climate::ClimateMode selected) { pid.make_call().set_mode(selected).perform(); };
  auto deliver = [&](float temp) {
    s.seen = true;
    s.delivered_at = s.now;
    s.temperature = temp;
    sensor.publish_state(temp);
  };
  require(baseline(heat) && baseline(cool) && !s.armed && s.sink == 0, "fresh process starts disarmed at baseline");
  set_mode(climate::CLIMATE_MODE_OFF);
  if (test == "restart") {
    require(global_preferences->sync(), "sync isolated host preferences");
    std::puts("PASS restart: baseline gains with prior preferences, sink disarmed");
    std::exit(0);
  }
  require(!s.start(Mode::NONE) && !s.start(mode), "reject unspecified mode or absent bus");
  s.bus = true;
  require(!s.start(mode), "reject missing damper proof");
  s.open.fill(true);
  require(!s.start(mode), "reject missing process input");
  const float driving_temp = heating ? 19.0f : 21.0f;
  deliver(driving_temp);
  if (heating) require(!s.start(mode), "reject missing supply input");
  s.supply.deliver(40.0f, s.now);
  require(s.start(mode) && !s.start(mode), "arm once with explicit single mode and interlocks");
  set_mode(native_mode);
  // Only the selected direction has a stock output, independent of mode routing.
  pid.start_autotune(0.05f, heating ? 0.10f : 0.0f, heating ? 0.0f : -0.10f);
  deliver(driving_temp);
  require(std::abs(s.sink - 0.10f) < 1e-5f && baseline(pid), "stock relay reaches only the selected synthetic sink");

  Stop expected = Stop::NONE;
  if (test == "heat-near-target" || test == "cool-near-target") {
    deliver(heating ? 19.95f : 20.05f);
    expected = Stop::NEAR_TARGET;
  } else if (test == "target-cutoff") {
    // Keep the stock relay on by driving the safety check directly with a
    // synthetic late sample; in normal stock operation its relay flips first.
    s.temperature = 20.2f;
    s.write(mode, 0.30f);
    expected = Stop::NEAR_TARGET;
  } else if (test == "supply-derating" || test == "supply-limit" || test == "invalid-supply") {
    s.supply.deliver(test == "supply-derating" ? 58.5f : (test == "supply-limit" ? 60.0f : NAN), s.now);
    expected = Stop::SUPPLY;
  } else if (test == "stale-supply") {
    s.now = SENSOR_MAX_AGE;
    deliver(driving_temp);
    expected = Stop::SUPPLY;
  } else if (test == "invalid-sensor") {
    deliver(std::numeric_limits<float>::infinity());
    expected = Stop::INVALID;
  } else if (test == "stale") {
    s.now = SENSOR_MAX_AGE;
    expected = Stop::STALE;
  } else if (test == "lost-bus") {
    s.bus = false;
    expected = Stop::BUS;
  } else if (test == "damper-lost") {
    s.open[2] = false;
    expected = Stop::DAMPER;
  } else if (test == "timeout") {
    for (s.now = 10000; s.now <= TIMEOUT; s.now += 10000) {
      s.supply.deliver(40.0f, s.now);
      deliver(driving_temp);
    }
    expected = Stop::TIMEOUT;
  } else if (test == "cancel") {
    s.abort(Stop::CANCEL);
    expected = Stop::CANCEL;
  }
  require(expected != Stop::NONE, "known fault case");
  s.poll();
  require(!s.armed && s.sink == 0 && s.stopped == expected, "fault latches and zeros sink");
  set_mode(climate::CLIMATE_MODE_OFF);
  require(s.raw == 0 && pid.get_output_value() == 0, "public climate OFF zeros stock output");
  restore(pid);
  s.bus = true;
  s.open.fill(true);
  s.supply.deliver(40.0f, s.now);
  deliver(driving_temp);
  require(!s.start(mode) && s.sink == 0, "no rearm after restoration of interlocks");

  if (test == "cancel") {
    // Negative lifecycle test with the gate still latched and no plant. An
    // externally generated waveform supplies crossings unrelated to the sink.
    for (int i = 0; i < 30 && baseline(pid); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
      deliver(i % 2 == 0 ? 21.0f : 19.0f);
      require(s.sink == 0 && s.raw == 0 && pid.get_output_value() == 0, "OFF and latched across waveform");
    }
    require(!baseline(pid) && std::isfinite(pid.get_kp()) && std::isfinite(pid.get_ki()) && std::isfinite(pid.get_kd()),
            "OFF failed to cancel: stock tuner completed and overwrote restored gains");
    std::puts("PASS cancel lifecycle: OFF kept output zero but late completion overwrote manual baseline");
    restore(pid);
    deliver(driving_temp);
    require(baseline(pid) && s.sink == 0, "post-completion setter readback remains baseline on next sample");
    // Separate persistence check: deliberately use non-baseline RAM values
    // before process exit, then reuse this preference directory on restart.
    pid.set_kp(0.9f);
    pid.set_ki(0.01f);
    pid.set_kd(0.3f);
    pid.publish_state();
  }
  require(global_preferences->sync(), "sync isolated host preferences");
  std::printf("PASS %s\n", env);
  std::exit(0);
}

}  // namespace autotune_host
