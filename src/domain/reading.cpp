/// Responsibility: Represent an immutable telemetry reading preserving raw value,
/// millisecond-normalized acquisition timestamp, identity, SPN, and sequence without
/// transformation.
/// Role: specialist
/// Orchestrated by: acquisition, queue, serialization, uplink, app
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Domain

#include "dauercollect/domain/reading.hpp"

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"

#include <chrono>
#include <string>
#include <utility>

namespace dauercollect::domain {
namespace {

[[nodiscard]] auto normalize_timestamp(Timestamp timestamp) noexcept -> Timestamp {
  constexpr auto earliest = std::chrono::ceil<std::chrono::milliseconds>(Timestamp::min());

  if (timestamp < earliest) {
    return earliest;
  }

  // Align in-memory precision with the serialization contract (truncated down to
  // milliseconds): guarantees `reading == parse(serialize(reading))` always holds, even when
  // the reading originates from `system_clock::now()` or `SO_TIMESTAMPNS`.
  return std::chrono::floor<std::chrono::milliseconds>(timestamp);
}

} // namespace

Reading::Reading(Equipment equipment, Spn spn, RawValue raw_value, Timestamp timestamp,
                 Sequence sequence)
    : equipment_{std::move(equipment)}, spn_{spn}, raw_value_{raw_value},
      timestamp_{normalize_timestamp(timestamp)}, sequence_{sequence} {}

auto Reading::equipment() const noexcept -> const Equipment& {
  return equipment_;
}

auto Reading::spn() const noexcept -> Spn {
  return spn_;
}

auto Reading::raw_value() const noexcept -> RawValue {
  return raw_value_;
}

auto Reading::timestamp() const noexcept -> Timestamp {
  return timestamp_;
}

auto Reading::sequence() const noexcept -> Sequence {
  return sequence_;
}

auto Reading::mqtt_topic() const -> std::string {
  return "dauer/" + equipment_.topic_name();
}

auto operator==(const Reading& lhs, const Reading& rhs) noexcept -> bool {
  return lhs.equipment() == rhs.equipment() && lhs.spn() == rhs.spn() &&
         lhs.raw_value() == rhs.raw_value() && lhs.timestamp() == rhs.timestamp() &&
         lhs.sequence() == rhs.sequence();
}

} // namespace dauercollect::domain
