#include "../components/comfortnet_furnace_support/supply_heat_guard.h"

#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <limits>

int main() {
  using namespace supply_heat_guard;
  Probe probe;
  auto check = [&](uint32_t now, float ceiling, Status expected, int heat) {
    const auto status = probe.status(now, ceiling);
    assert(status == expected);
    assert(probe.limit(45, status, ceiling) == heat);
    assert(probe.limit(0, status, ceiling) == 0);
  };
  const auto nan = std::numeric_limits<float>::quiet_NaN();
  const auto inf = std::numeric_limits<float>::infinity();
  check(0, 60, Status::MISSING, 0);
  probe.deliver(55, 0);
  check(34999, 60, Status::OK, 45);
  check(35000, 60, Status::STALE, 0);
  check(1, 60, Status::STALE, 0);  // Latched, even after a full clock wrap.
  probe.deliver(55, UINT32_MAX - 100u);
  check(1000, 60, Status::OK, 45);  // Still fresh across short rollover.
  for (float bad : {nan, inf, -inf}) {
    probe.deliver(bad, 2000);
    check(2000, 60, Status::INVALID, 0);
    probe.deliver(57, 3000);
    check(3000, bad, Status::INVALID_CEILING, 0);
    check(3000, 60, Status::OK, 45);
  }
  probe.deliver(58.5f, 4000);
  check(4000, 60, Status::DERATING, 23);
  probe.deliver(60, 5000);
  check(5000, 60, Status::LIMIT, 0);
  probe.deliver(61, 6000);
  check(6000, 60, Status::LIMIT, 0);
  probe.deliver(40, 7000);
  check(7000, 60, Status::OK, 45);
  std::puts("supply heat guard: PASS");
}
