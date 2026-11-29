#pragma once

#include <cmath>
#include <cstdint>

namespace supply_heat_guard {

enum class Status { OK, MISSING, INVALID, STALE, INVALID_CEILING, LIMIT, DERATING };

inline const char *reason(Status status) {
  switch (status) {
    case Status::MISSING: return "missing";
    case Status::INVALID: return "invalid";
    case Status::STALE: return "stale";
    case Status::INVALID_CEILING: return "invalid_ceiling";
    case Status::LIMIT: return "limit";
    case Status::DERATING: return "derating";
    default: return "ok";
  }
}

struct Probe {
  // 15 s polling: tolerate one missed delivery plus 5 s of scheduling margin.
  static constexpr uint32_t MAX_AGE_MS = 35000;

  void deliver(float c, uint32_t now) {
    c_ = c;
    delivered_at_ = now;
    status_ = std::isfinite(c) ? Status::OK : Status::INVALID;
  }

  Status status(uint32_t now, float ceiling) {
    // Latch expiration until another delivery; rollover cannot revive it.
    if (status_ == Status::OK && now - delivered_at_ >= MAX_AGE_MS)
      status_ = Status::STALE;
    if (status_ != Status::OK) return status_;
    if (!std::isfinite(ceiling)) return Status::INVALID_CEILING;
    if (c_ >= ceiling) return Status::LIMIT;
    if (c_ > ceiling - 3.0f) return Status::DERATING;
    return Status::OK;
  }

  int limit(int requested, Status status, float ceiling) const {
    if (status == Status::OK) return requested;
    if (status == Status::DERATING)
      return static_cast<int>(std::round(requested * ((ceiling - c_) / 3.0f)));
    return 0;
  }

 private:
  Status status_{Status::MISSING};
  uint32_t delivered_at_{0};
  float c_{0};
};

// Single Dallas supply probe used by the firmware lambdas.
inline Probe &dallas_supply() {
  static Probe probe;
  return probe;
}

}  // namespace supply_heat_guard
