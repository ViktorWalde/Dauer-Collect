#pragma once

/// Responsibility: Represent an immutable telemetry reading preserving raw value,
/// millisecond-normalized acquisition timestamp, identity, SPN, and sequence without
/// transformation.
/// Role: specialist
/// Orchestrated by: acquisition, queue, serialization, uplink, app
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Domain

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"

#include <cstdint>
#include <string>

namespace dauercollect::domain {

/// Immutable telemetry reading: a single parameter sample at a point in time.
///
/// Transports what was acquired without alteration. Once constructed, it never mutates (no
/// setters). Domain invariants:
/// - `raw_value` is the raw value, with no scaling or offset;
/// - `timestamp` is the acquisition instant, never recomputed later;
/// - equipment, SPN, and sequence are preserved as received.
class Reading final {
public:
  using RawValue = std::uint64_t;
  using Sequence = std::uint64_t;

  Reading(Equipment equipment, Spn spn, RawValue raw_value, Timestamp timestamp, Sequence sequence);

  [[nodiscard]] auto equipment() const noexcept -> const Equipment&;
  [[nodiscard]] auto spn() const noexcept -> Spn;
  [[nodiscard]] auto raw_value() const noexcept -> RawValue;
  [[nodiscard]] auto timestamp() const noexcept -> Timestamp;
  [[nodiscard]] auto sequence() const noexcept -> Sequence;

  /// Target MQTT topic for this reading: `dauer/<fleet>/<id>`.
  [[nodiscard]] auto mqtt_topic() const -> std::string;

private:
  Equipment equipment_;
  Spn spn_;
  RawValue raw_value_;
  Timestamp timestamp_;
  Sequence sequence_;
};

/// Value equality: identical acquisition across every field.
///
/// The queue uses this equality to match `ack` against the published reading. Comparing all
/// fields rather than only `(equipment, sequence)` keeps the queue honest: if two distinct
/// readings were ever assigned the same sequence, `ack` would fail instead of silently
/// discarding the wrong reading.
[[nodiscard]] auto operator==(const Reading& lhs, const Reading& rhs) noexcept -> bool;

} // namespace dauercollect::domain
