#include "../components/comfortnet_furnace_support/hourly_fan_runtime.h"

#include <cassert>
#include <cmath>
#include <limits>

using hourly_fan_runtime::Blower;
using hourly_fan_runtime::Runtime;
using hourly_fan_runtime::blower_state;

constexpr uint32_t minute = Runtime::MINUTE_MS;
constexpr uint32_t hour = Runtime::HOUR_MS;

// Report an unchanged state every ten seconds over [start, end).
void samples(Runtime &runtime, uint32_t start, uint32_t end, Blower blower) {
  for (uint32_t elapsed = 0; elapsed < end - start; elapsed += 10000) {
    runtime.observe(start + elapsed, blower);
  }
}

int main() {
  const Blower off = blower_state(0, 0);
  const Blower heat = blower_state(0, 900);
  const Blower cool = blower_state(0, 1200);
  const Blower fan = blower_state(50, 0);
  assert(off == Blower::OFF);
  assert(heat == Blower::ON && cool == Blower::ON && fan == Blower::ON);
  assert(blower_state(127.5f, 65535) == Blower::UNKNOWN);
  assert(blower_state(NAN, NAN) == Blower::UNKNOWN);

  Runtime runtime;
  runtime.observe(0, Blower::UNKNOWN);
  assert(!runtime.poll(hour));
  assert(!runtime.needs_fan(hour, 20, true, 0, 0));
  samples(runtime, hour, hour + 10 * minute, heat);
  samples(runtime, hour + 10 * minute, hour + 15 * minute, cool);
  samples(runtime, hour + 15 * minute, hour + 20 * minute, fan);
  samples(runtime, hour + 20 * minute, 2 * hour, off);
  assert(!runtime.poll(2 * hour - 1));
  assert(runtime.poll(2 * hour));
  assert(!runtime.poll(2 * hour));
  assert(runtime.last_hour_valid() && runtime.last_hour_ms() == 20 * minute);
  assert(!runtime.needs_fan(2 * hour, 0, true, 0, 0));
  assert(!runtime.needs_fan(2 * hour, NAN, true, 0, 0));
  assert(!runtime.needs_fan(2 * hour, 20, true, 0, 0));
  assert(!runtime.needs_fan(2 * hour, 25, false, 0, 0));
  assert(runtime.needs_fan(2 * hour, 25, true, 0, 0));
  assert(!runtime.needs_fan(2 * hour, 25, true, 30, 0));
  assert(!runtime.needs_fan(2 * hour, 25, true, 0, 30));

  samples(runtime, 2 * hour, 2 * hour + 3 * minute, heat);
  assert(runtime.needs_fan(2 * hour + 3 * minute, 25, true, 0, 0));
  samples(runtime, 2 * hour + 3 * minute, 2 * hour + 5 * minute, fan);
  assert(runtime.needs_fan(2 * hour + 5 * minute - 1, 25, true, 0, 0));
  assert(!runtime.needs_fan(2 * hour + 5 * minute, 25, true, 0, 0));
  samples(runtime, 2 * hour + 5 * minute, 3 * hour, off);
  assert(runtime.poll(3 * hour));
  assert(runtime.last_hour_valid() && runtime.last_hour_ms() == 5 * minute);

  // Missing status stops a top-up and invalidates the affected hour.
  assert(runtime.needs_fan(3 * hour, 25, true, 0, 0));
  assert(!runtime.needs_fan(3 * hour + Runtime::MAX_SAMPLE_AGE_MS, 25, true, 0, 0));
  samples(runtime, 3 * hour + minute, 4 * hour, off);
  assert(runtime.poll(4 * hour));
  assert(!runtime.last_hour_valid());
  assert(!runtime.needs_fan(4 * hour, 25, true, 0, 0));
  samples(runtime, 4 * hour, 5 * hour, off);
  assert(runtime.poll(5 * hour));
  assert(runtime.last_hour_valid() && runtime.last_hour_ms() == 0);

  // Fresh OFF reports never pay down the deficit. Renewals must not keep the
  // request alive forever, even when the reported status itself is valid.
  Runtime unconfirmed;
  samples(unconfirmed, 0, hour, off);
  for (uint32_t t = hour; t < hour + minute; t += 15000) {
    unconfirmed.observe(t, off);
    assert(unconfirmed.needs_fan(t, 10, true, 0, 0));
    unconfirmed.track_top_up(t, true);
  }
  unconfirmed.observe(hour + minute, off);
  assert(!unconfirmed.needs_fan(hour + minute, 10, true, 0, 0));
  assert(unconfirmed.top_up_unconfirmed());
  unconfirmed.track_top_up(hour + minute, false);
  samples(unconfirmed, hour + minute, 2 * hour, off);
  assert(!unconfirmed.needs_fan(2 * hour, 10, true, 0, 0));
  assert(unconfirmed.last_hour_valid() && unconfirmed.last_hour_ms() == 0);

  // Later physical blower operation clears the block. Confirmed top-up can
  // run beyond the proof timeout and still stops at the original deficit.
  unconfirmed.observe(2 * hour, heat);
  assert(!unconfirmed.top_up_unconfirmed());
  assert(!unconfirmed.needs_fan(2 * hour, 2, true, 40, 0));
  assert(unconfirmed.needs_fan(2 * hour, 2, true, 0, 0));
  unconfirmed.track_top_up(2 * hour, true);
  const uint32_t past_timeout = 2 * hour + minute + 10000;
  samples(unconfirmed, 2 * hour, past_timeout, fan);
  assert(unconfirmed.needs_fan(past_timeout, 2, true, 0, 0));
  samples(unconfirmed, past_timeout, 2 * hour + 2 * minute, fan);
  assert(!unconfirmed.needs_fan(2 * hour + 2 * minute, 2, true, 0, 0));
  assert(!unconfirmed.top_up_unconfirmed());

  // A sample interval straddling the exact hour boundary is split, even on millis() wrap.
  Runtime wrapped;
  const uint32_t start = std::numeric_limits<uint32_t>::max() - hour / 2;
  samples(wrapped, start, start + hour - 10000, off);
  wrapped.observe(start + hour - 10000, fan);
  wrapped.observe(start + hour + 10000, off);
  assert(wrapped.poll(start + hour + 10000));
  assert(wrapped.last_hour_valid() && wrapped.last_hour_ms() == 10000);
  samples(wrapped, start + hour + 10000, start + 2 * hour, off);
  assert(wrapped.poll(start + 2 * hour));
  assert(wrapped.last_hour_valid() && wrapped.last_hour_ms() == 10000);
}
