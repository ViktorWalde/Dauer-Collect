/// Responsibility: Implement CRC-protected encoding and parsing of journal lines (`P`, `A`, `S`).
/// Role: specialist
/// Orchestrated by: queue/journal_reading_queue
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Durable Queue

#include "journal_format.hpp"

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/platform/crc32.hpp"
#include "dauercollect/platform/number_scanning.hpp"
#include "dauercollect/serialization/reading_json.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace dauercollect::queue::detail {
namespace {

constexpr std::size_t crc_digits = 8;
constexpr std::size_t crc_line_prefix_size = 2 + crc_digits + 1;

[[nodiscard]] auto parse_crc(std::string_view text) noexcept -> std::optional<std::uint32_t> {
  std::uint32_t value = 0;

  // Require all eight hex digits so a line truncated inside the checksum field cannot
  // appear well-formed.
  if (text.size() != crc_digits || !platform::parse_fixed_hex(text, value)) {
    return std::nullopt;
  }

  return value;
}

[[nodiscard]] auto verify_crc_line(std::string_view line, char marker) noexcept
    -> std::optional<std::string_view> {
  if (line.size() <= crc_line_prefix_size || line[0] != marker || line[1] != ' ' ||
      line[crc_line_prefix_size - 1] != ' ') {
    return std::nullopt;
  }

  const auto expected_crc = parse_crc(line.substr(2, crc_digits));
  const auto payload = line.substr(crc_line_prefix_size);

  // Verify CRC before parsing payload so bit-rot that still resembles valid text cannot
  // silently become corrupted state.
  if (!expected_crc.has_value() || platform::crc32(payload) != *expected_crc) {
    return std::nullopt;
  }

  return payload;
}

} // namespace

auto format_push_line(std::string_view payload) -> std::string {
  return std::format("{} {:08x} {}\n", push_marker, platform::crc32(payload), payload);
}

auto format_ack_line() -> std::string {
  return std::format("{}\n", ack_marker);
}

auto format_sequence_line(const domain::Equipment& equipment, domain::Reading::Sequence sequence)
    -> std::string {
  const auto payload = std::format("{} {} {}", equipment.fleet(), equipment.id(), sequence);
  return std::format("{} {:08x} {}\n", sequence_marker, platform::crc32(payload), payload);
}

auto parse_push_line(std::string_view line) -> std::optional<domain::Reading> {
  const auto payload = verify_crc_line(line, push_marker);

  if (!payload.has_value()) {
    return std::nullopt;
  }

  return serialization::parse_journal_record(*payload);
}

auto parse_sequence_line(std::string_view line)
    -> std::optional<std::pair<domain::Equipment, domain::Reading::Sequence>> {
  const auto payload = verify_crc_line(line, sequence_marker);

  if (!payload.has_value()) {
    return std::nullopt;
  }

  const auto first_space = payload->find(' ');

  if (first_space == std::string_view::npos) {
    return std::nullopt;
  }

  const auto second_space = payload->find(' ', first_space + 1);

  if (second_space == std::string_view::npos ||
      payload->find(' ', second_space + 1) != std::string_view::npos) {
    return std::nullopt;
  }

  const auto fleet = payload->substr(0, first_space);
  const auto equipment_id = payload->substr(first_space + 1, second_space - first_space - 1);
  const auto sequence_text = payload->substr(second_space + 1);

  domain::Reading::Sequence sequence = 0;

  if (!platform::parse_exact(sequence_text, sequence) || sequence == 0) {
    return std::nullopt;
  }

  try {
    return std::pair{domain::Equipment{std::string{fleet}, std::string{equipment_id}}, sequence};
  } catch (const std::invalid_argument&) {
    return std::nullopt;
  }
}

} // namespace dauercollect::queue::detail
