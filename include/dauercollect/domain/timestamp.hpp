#pragma once

/// Responsibility: Format and strictly parse UTC ISO 8601 millisecond timestamps with range
/// validation against representable `system_clock` bounds.
/// Role: specialist
/// Orchestrated by: domain/reading, serialization
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Domain

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace dauercollect::domain {

/// Acquisition instant of a reading, on the system wall-clock scale.
///
/// Single domain name for "when this was read". Exists so queue, serialization, and uplink
/// share the same type instead of repeating `std::chrono::system_clock::time_point` in every
/// layer.
using Timestamp = std::chrono::system_clock::time_point;

/// Formats a timestamp in ISO 8601 UTC with milliseconds: `2026-07-07T12:34:56.789Z`.
///
/// Contract required by the MQTT payload:
/// - always UTC, never the host's local timezone;
/// - exactly three millisecond digits, zero-padded on the left;
/// - sub-millisecond resolution is truncated, never rounded, so the formatted instant is
///   never later than the acquisition instant.
[[nodiscard]] auto format_iso8601_utc(Timestamp timestamp) -> std::string;

/// Parses back the format produced by `format_iso8601_utc`.
///
/// Exists for the durable queue: restarting the process means reconstructing readings from
/// disk, and a timestamp that does not round-trip identically would misreport the
/// acquisition instant. Accepts only the exact contract format
/// (`YYYY-MM-DDThh:mm:ss.mmmZ`); anything else is treated as a corrupt record and returns
/// `std::nullopt` instead of throwing, because on-disk corruption is expected input.
///
/// Also rejects syntactically valid instants that `Timestamp` cannot represent. On
/// libstdc++, `system_clock` counts 64-bit nanoseconds covering only 1677-09-21 through
/// 2262-04-11; converting `0000-01-01` without bounds checking causes signed integer
/// overflow.
[[nodiscard]] auto parse_iso8601_utc(std::string_view text) -> std::optional<Timestamp>;

} // namespace dauercollect::domain
