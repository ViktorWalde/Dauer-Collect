#pragma once

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"

#include <chrono>
#include <cstdint>
#include <string>

namespace dauercollect::testing {

/// Exact UTC instant constructed from calendar date and time of day.
///
/// Every test in this project uses fixed timestamps, never `now()`. A test that reads the
/// wall clock depends on timezone, DST, and execution time; when it fails in CI at 3 a.m.,
/// nobody can reproduce it.
[[nodiscard]] inline auto utc_timestamp(std::chrono::year_month_day date,
                                        std::chrono::microseconds time_of_day)
    -> domain::Timestamp {
  return std::chrono::sys_days{date} + time_of_day;
}

/// Reference timestamp used across fixtures: 2026-07-07T12:34:56.789Z.
[[nodiscard]] inline auto reference_timestamp() -> domain::Timestamp {
  return utc_timestamp(std::chrono::year{2026} / 7 / 7,
                       std::chrono::hours{12} + std::chrono::minutes{34} +
                           std::chrono::seconds{56} + std::chrono::milliseconds{789});
}

[[nodiscard]] inline auto sample_equipment(const std::string& id = "colheitadeira-01")
    -> domain::Equipment {
  return domain::Equipment{"fazenda-norte", id};
}

/// Predictable reading whose only varying axis is its sequence number.
///
/// The sequence also feeds into `raw_value` and `timestamp` so no two readings are equal by
/// accident: a queue test that matched the wrong reading would silently pass if all fixtures
/// were identical.
[[nodiscard]] inline auto sample_reading(domain::Reading::Sequence sequence,
                                         const std::string& id = "colheitadeira-01")
    -> domain::Reading {
  return domain::Reading{
      sample_equipment(id),
      domain::Spn{190U},
      1000U + sequence,
      reference_timestamp() + std::chrono::milliseconds{static_cast<std::int64_t>(sequence)},
      sequence,
  };
}

} // namespace dauercollect::testing
