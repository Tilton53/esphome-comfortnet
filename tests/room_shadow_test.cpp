#include "../components/comfortnet_furnace_support/room_shadow.h"

#include <cassert>
#include <cstring>
#include <limits>

using namespace room_shadow;

static void expect(Result result, int percent, const char *status) {
  assert(result.percent == percent);
  assert(std::strcmp(result.status, status) == 0);
}

int main() {
  Delivery first, second;
  constexpr uint64_t timeout_ms = 1000;
  // Cross the 32-bit millis boundary and prove each room expires independently.
  constexpr uint64_t start = UINT32_MAX - 500;
  auto evaluate = [&](const Delivery &room, uint64_t now_ms = start, bool connected = true,
                      int direction = HEAT, float offset = 0, float deadband = 1,
                      bool sensors_agree = true, bool hallway_blocked = false,
                      float target = 70) {
    return room_shadow::evaluate(room, now_ms, connected, timeout_ms, direction, target, offset,
                                 deadband, sensors_agree, hallway_blocked);
  };

  expect(evaluate(first), 0, "awaiting_delivery");
  receive(first, 68, start);
  expect(evaluate(first), 20, "request_heat");
  expect(evaluate(first, start, true, HEAT, 2), 60, "request_heat");
  expect(evaluate(first, start, true, HEAT, -1), 0, "no_request");
  expect(evaluate(first, start, true, HEAT, 0, 2), 0, "no_request");
  expect(evaluate(first, start, true, COOL), 0, "no_request");
  expect(evaluate(first, start, true, COOL, -4), 20, "request_cool");
  expect(evaluate(first, start, true, COOL, -20), 100, "request_cool");
  expect(evaluate(first, start, true, NONE), 0, "no_thermal_direction");
  expect(evaluate(first, start, true, HEAT, 0, 1, false), 0, "blocked_sensors");
  expect(evaluate(first, start, true, HEAT, 0, 1, true, true), 0, "blocked_hallway");
  expect(evaluate(first, start, true, COOL, -4, 1, true, true), 0, "blocked_hallway");
  expect(evaluate(first, start, true, HEAT, 0, 1, true, false, NAN), 0, "invalid_target_or_deadband");

  receive(second, 68, start + 200);
  expect(evaluate(first, start + timeout_ms - 1), 20, "request_heat");
  expect(evaluate(first, start + timeout_ms), 0, "stale_delivery");
  expect(evaluate(second, start + timeout_ms), 20, "request_heat");
  receive(first, 68, start + timeout_ms);  // Same value, but a new delivery.
  expect(evaluate(first, start + timeout_ms), 20, "request_heat");
  expect(evaluate(first, start + timeout_ms, false), 0, "api_disconnected");
  invalidate(first);  // Disconnect callback, even if another API client stays connected.
  invalidate(second);
  expect(evaluate(first, start + timeout_ms + 1), 0, "awaiting_delivery");
  receive(first, NAN, start + timeout_ms + 2);
  expect(evaluate(first, start + timeout_ms + 2), 0, "invalid_delivery");
  receive(first, 68, start + timeout_ms + 3);
  expect(evaluate(first, start + timeout_ms + 3), 20, "request_heat");
  expect(evaluate(second, start + timeout_ms + 3), 0, "awaiting_delivery");
  receive(first, std::numeric_limits<float>::infinity(), start + timeout_ms + 4);
  expect(evaluate(first, start + timeout_ms + 4), 0, "invalid_delivery");
}
