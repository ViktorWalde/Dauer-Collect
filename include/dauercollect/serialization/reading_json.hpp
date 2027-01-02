#pragma once

/// Responsibility: Serialize readings to the MQTT JSON payload and journal record wire
/// formats and strictly parse journal records back into validated domain readings.
/// Role: specialist
/// Orchestrated by: queue, uplink
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Serialization

#include "dauercollect/domain/reading.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace dauercollect::serialization {

/// JSON payload published to the broker according to the uplink contract.
///
/// Contains only `spn`, `raw_value`, `timestamp`, and `sequence`: equipment identity is
/// already carried by the topic (`dauer/{fleet}/{equipment}`), and repeating it in the body
/// would create two sources of truth that could diverge.
[[nodiscard]] auto to_mqtt_payload(const domain::Reading& reading) -> std::string;

/// Single-line record for the durable queue.
///
/// Unlike the MQTT payload, this includes equipment identity: on disk there is no topic to
/// carry it, and without it a restarted process would not know where to publish pending
/// readings.
[[nodiscard]] auto to_journal_record(const domain::Reading& reading) -> std::string;

/// Reconstructs a reading written by `to_journal_record`.
///
/// Deliberately a parser for our own record format rather than a general-purpose JSON
/// parser: accepts whitespace and arbitrary key order, but rejects everything this project
/// never writes (escapes, nesting, fractional numbers, duplicate or missing keys). A
/// malformed record represents on-disk corruption rather than a programming bug, so it
/// returns `std::nullopt`; the queue decides how to handle the bad line.
[[nodiscard]] auto parse_journal_record(std::string_view record) -> std::optional<domain::Reading>;

} // namespace dauercollect::serialization
