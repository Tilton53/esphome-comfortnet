#pragma once

// Conventional include guard for compatibility with legacy include patterns
#ifndef COMFORTNET_FURNACE_SUPPORT_HALLWAY_FALLBACK_H
#define COMFORTNET_FURNACE_SUPPORT_HALLWAY_FALLBACK_H

#include <cmath>
#include <cstdint>
#include <limits>

namespace hallway_fallback {
constexpr float kNan = std::numeric_limits<float>::quiet_NaN();
constexpr uint32_t RETURN_MAX_AGE_MS = 35000;

// The thermostat publisher owns one explicit source state so every consumer
// sees the same selection that produced the last published temperature.
enum class Source : uint8_t {
  UNKNOWN = 0,   // No selection has been published yet.
  GENUINE,       // Valid buffered hallway within the mismatch gate.
  FALLBACK,      // Estimated from a fresh return plus the last genuine pair.
  UNAVAILABLE,   // Neither source is usable; no temperature published.
};

// Conservative additive widening applied symmetrically to both configured
// deadband edges only while estimated hallway fallback is active.
struct Config {
  float nominal_low_c;
  float nominal_high_c;
  float widening_c;

  bool valid() const {
    return std::isfinite(nominal_low_c) && std::isfinite(nominal_high_c) &&
           nominal_low_c <= nominal_high_c && std::isfinite(widening_c) && widening_c >= 0.0f &&
           nominal_low_c - widening_c <= nominal_high_c + widening_c;
  }
  float effective_low(bool active) const {
    return active ? nominal_low_c - widening_c : nominal_low_c;
  }
  float effective_high(bool active) const {
    return active ? nominal_high_c + widening_c : nominal_high_c;
  }
};

struct State {
  float last_paired_offset_f = kNan;

  // Capture only from a finite, genuinely paired hallway and return reading.
  bool capture_pair(float hallway_f, float return_f, float max_delta_f) {
    if (!std::isfinite(hallway_f) || !std::isfinite(return_f) ||
        !std::isfinite(max_delta_f) || std::fabs(hallway_f - return_f) > max_delta_f) {
      return false;
    }
    last_paired_offset_f = hallway_f - return_f;
    return true;
  }

  // Fail closed unless a fresh finite return and genuine paired offset exist.
  // This never substitutes an estimate for a genuine hallway observation.
  bool estimated_hallway_f(float return_f, uint32_t return_age_ms, float *estimate_f) const {
    if (estimate_f == nullptr) return false;
    *estimate_f = kNan;
    if (!std::isfinite(return_f) || return_age_ms >= RETURN_MAX_AGE_MS ||
        !std::isfinite(last_paired_offset_f)) {
      return false;
    }
    *estimate_f = return_f + last_paired_offset_f;
    return std::isfinite(*estimate_f);
  }
};

}  // namespace hallway_fallback

#endif  // COMFORTNET_FURNACE_SUPPORT_HALLWAY_FALLBACK_H