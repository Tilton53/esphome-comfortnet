#include <cassert>
#include <limits>

#include "../components/comfortnet_furnace_support/thermal_cycle_guard.h"

int main() {
  using thermal_cycle_guard::Guard;
  using thermal_cycle_guard::pid_percent;
  constexpr uint32_t five_minutes = 300000;

  assert(pid_percent(0.1499f, 15) == 0);  // Would otherwise round to 15%.
  assert(pid_percent(0.15f, 15) == 15);
  assert(pid_percent(0.16f, 15) == 16);
  assert(pid_percent(0.16f, 20) == 0);
  assert(pid_percent(0.02f, 0) == 2);
  assert(pid_percent(0.0f, 0) == 0);
  assert(pid_percent(-0.1f, 15) == 0);
  assert(pid_percent(std::numeric_limits<float>::quiet_NaN(), 15) == 0);
  assert(pid_percent(1.1f, 100) == 100);

  Guard cycle(0);
  assert(cycle.inhibit(20, 0, five_minutes - 1, five_minutes));
  assert(!cycle.inhibit(20, 0, five_minutes, five_minutes));
  cycle.observe(five_minutes, 20, true, 0, true);
  assert(!cycle.inhibit(30, 0, 310000, five_minutes));  // Modulation is not a restart.
  assert(!cycle.inhibit(0, 0, 310000, five_minutes));   // Stops are never held.
  assert(cycle.inhibit(0, 20, 310000, 0));            // Clear heat before cooling.

  cycle.observe(310000, 0, false, 0, true);  // Clear was rejected.
  assert(cycle.inhibit(0, 20, 320000, five_minutes));
  cycle.observe(320000, 0, true, 0, true);
  cycle.observe(400000, 0, true, 0, true);  // Idle refresh does not restart the clock.
  assert(cycle.inhibit(20, 0, 619999, five_minutes));
  assert(!cycle.inhibit(0, 20, 620000, five_minutes));
  assert(!cycle.inhibit(0, 20, 320000, 0));
  cycle.observe(620000, 0, true, 20, true);
  assert(cycle.inhibit(20, 0, 630000, five_minutes));
  cycle.observe(630000, 0, true, 0, true);
  assert(cycle.inhibit(0, 20, 929999, five_minutes));

  constexpr uint32_t before_wrap = UINT32_MAX - 100;
  Guard wrap(before_wrap);
  assert(wrap.inhibit(20, 0, before_wrap + five_minutes - 1, five_minutes));
  assert(!wrap.inhibit(20, 0, before_wrap + five_minutes, five_minutes));
  wrap.tick(before_wrap + Guard::MAX_OFF_MS);
  assert(!wrap.inhibit(20, 0, before_wrap, five_minutes));
}
