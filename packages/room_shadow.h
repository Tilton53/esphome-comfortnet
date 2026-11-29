#pragma once

#include <cmath>
#include <cstdint>
#include <tuple>

namespace room_shadow {

enum Direction { NONE, HEAT, COOL };

struct Result {
  int percent;
  const char *status;
};

// This record is exclusively for diagnostics. Legacy control still reads the raw sensor.
enum SampleState : uint8_t { AWAITING, VALID, INVALID };
using Delivery = std::tuple<float, uint64_t, uint8_t>;  // °F, monotonic ms, SampleState

inline void receive(Delivery &delivery, float temperature_f, uint64_t now_ms) {
  if (std::isfinite(temperature_f)) {
    delivery = {temperature_f, now_ms, VALID};
  } else {
    std::get<2>(delivery) = INVALID;
  }
}

inline void invalidate(Delivery &delivery) { delivery = {}; }

inline Result evaluate(const Delivery &delivery, uint64_t now_ms, bool api_connected, uint64_t timeout_ms,
                       int direction, float central_target_f, float offset_f, float deadband_f,
                       bool sensors_agree, bool hallway_guard_blocked) {
  const auto &[temperature_f, delivered_ms, state] = delivery;
  if (!api_connected) return {0, "api_disconnected"};
  if (state != VALID) return {0, state == INVALID ? "invalid_delivery" : "awaiting_delivery"};
  if (now_ms - delivered_ms >= timeout_ms) return {0, "stale_delivery"};
  if (direction != HEAT && direction != COOL) return {0, "no_thermal_direction"};
  if (!sensors_agree) return {0, "blocked_sensors"};
  if (hallway_guard_blocked) return {0, "blocked_hallway"};

  const float target_f = central_target_f + offset_f;
  if (!std::isfinite(target_f) || !std::isfinite(deadband_f) || deadband_f < 0.0f)
    return {0, "invalid_target_or_deadband"};
  const float excess_f = direction == HEAT ? target_f - deadband_f - temperature_f
                                           : temperature_f - target_f - deadband_f;
  if (excess_f <= 0.0f) return {0, "no_request"};
  const int percent = static_cast<int>(std::fmin(100.0f, excess_f * 20.0f));
  return {percent, percent == 0 ? "no_request" : (direction == HEAT ? "request_heat" : "request_cool")};
}

}  // namespace room_shadow
