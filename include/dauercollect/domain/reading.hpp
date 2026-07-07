#pragma once

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/spn.hpp"

#include <chrono>
#include <cstdint>
#include <string>

namespace dauercollect::domain {

class Reading final {
public:
  using RawValue = std::uint64_t;
  using Timestamp = std::chrono::system_clock::time_point;
  using Sequence = std::uint64_t;

  Reading(Equipment equipment, Spn spn, RawValue raw_value, Timestamp timestamp, Sequence sequence);

  [[nodiscard]] auto equipment() const noexcept -> const Equipment&;
  [[nodiscard]] auto spn() const noexcept -> Spn;
  [[nodiscard]] auto raw_value() const noexcept -> RawValue;
  [[nodiscard]] auto timestamp() const noexcept -> Timestamp;
  [[nodiscard]] auto sequence() const noexcept -> Sequence;
  [[nodiscard]] auto mqtt_topic() const -> std::string;

private:
  Equipment equipment_;
  Spn spn_;
  RawValue raw_value_;
  Timestamp timestamp_;
  Sequence sequence_;
};

} // namespace dauercollect::domain
