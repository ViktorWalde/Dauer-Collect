#pragma once

/// Responsibility: Encode and decode append-only journal lines (`P`, `A`, `S`) with CRC-32
/// framing and strict line-length bounds.
/// Role: specialist
/// Orchestrated by: queue/journal_reading_queue
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Durable Queue

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace dauercollect::queue::detail {

/// Marker for an enqueued reading followed by its CRC-32 and JSON record.
inline constexpr char push_marker = 'P';

/// Marker confirming that the oldest pending reading was published and acknowledged.
inline constexpr char ack_marker = 'A';

/// Marker for a per-equipment sequence watermark persisted during compaction (D-01).
inline constexpr char sequence_marker = 'S';

/// Maximum accepted journal line length during replay (N-06).
///
/// A typical record is ~150 bytes; 8 KiB accommodates long identifiers comfortably while
/// preventing a corrupted file without newlines from growing memory unboundedly.
inline constexpr std::size_t max_journal_line_length = std::size_t{8} * 1024;

/// Formats a `P <crc32> <json>\n` record line.
[[nodiscard]] auto format_push_line(std::string_view payload) -> std::string;

/// Formats an `A\n` acknowledgement line.
[[nodiscard]] auto format_ack_line() -> std::string;

/// Formats an `S <crc32> <fleet> <equipment> <sequence>\n` watermark line.
[[nodiscard]] auto format_sequence_line(const domain::Equipment& equipment,
                                        domain::Reading::Sequence sequence) -> std::string;

/// Decodes a `P` line after validating its CRC-32 checksum.
[[nodiscard]] auto parse_push_line(std::string_view line) -> std::optional<domain::Reading>;

/// Decodes an `S` watermark line after validating its CRC-32 checksum.
[[nodiscard]] auto parse_sequence_line(std::string_view line)
    -> std::optional<std::pair<domain::Equipment, domain::Reading::Sequence>>;

} // namespace dauercollect::queue::detail
