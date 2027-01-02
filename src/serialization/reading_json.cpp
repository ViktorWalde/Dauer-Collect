/// Responsibility: Serialize readings to the MQTT JSON payload and journal record wire
/// formats and strictly parse journal records back into validated domain readings.
/// Role: specialist
/// Orchestrated by: queue, uplink
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Serialization

#include "dauercollect/serialization/reading_json.hpp"

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"
#include "dauercollect/platform/number_scanning.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace dauercollect::serialization {
namespace {

/// Sequential scanner for the journal record format.
///
/// Tracks its own cursor instead of returning chained sub-views: each `read_*` advances the
/// cursor and returns empty on the first mismatch, so callers only check the result and
/// never recompute offsets.
class RecordScanner final {
public:
  explicit RecordScanner(std::string_view text) noexcept : text_{text} {}

  auto skip_whitespace() noexcept -> void {
    while (position_ < text_.size() && is_whitespace(text_[position_])) {
      ++position_;
    }
  }

  /// Consumes `expected` if it is the next non-whitespace character.
  [[nodiscard]] auto consume(char expected) noexcept -> bool {
    skip_whitespace();

    if (position_ >= text_.size() || text_[position_] != expected) {
      return false;
    }

    ++position_;
    return true;
  }

  /// Simple JSON string: no escape sequences, no control characters.
  [[nodiscard]] auto read_string() -> std::optional<std::string> {
    if (!consume('"')) {
      return std::nullopt;
    }

    const std::size_t start = position_;

    while (position_ < text_.size() && text_[position_] != '"') {
      const char character = text_[position_];

      // A `\` here means the line was not written by this project (the domain forbids it in
      // identifiers). Treating it as corruption is safer than implementing unescaping that
      // legitimate inputs would never exercise.
      if (character == '\\' || static_cast<unsigned char>(character) < 0x20U) {
        return std::nullopt;
      }

      ++position_;
    }

    if (position_ >= text_.size()) {
      return std::nullopt;
    }

    std::string value{text_.substr(start, position_ - start)};
    ++position_;
    return value;
  }

  /// Unsigned integer with no `+`, no leading zeros, and no fractional or exponent suffix.
  [[nodiscard]] auto read_unsigned() noexcept -> std::optional<std::uint64_t> {
    skip_whitespace();

    const auto scanned = platform::scan_unsigned(text_.substr(position_));

    if (!scanned.has_value()) {
      return std::nullopt;
    }

    position_ += scanned->length;

    if (position_ < text_.size() &&
        (text_[position_] == '.' || text_[position_] == 'e' || text_[position_] == 'E')) {
      return std::nullopt;
    }

    return scanned->value;
  }

  /// Returns true when only trailing whitespace remains.
  [[nodiscard]] auto at_end() noexcept -> bool {
    skip_whitespace();
    return position_ >= text_.size();
  }

private:
  [[nodiscard]] static auto is_whitespace(char character) noexcept -> bool {
    return character == ' ' || character == '\t' || character == '\n' || character == '\r';
  }

  std::string_view text_;
  std::size_t position_{0};
};

/// Raw parsed fields of a record prior to domain type construction.
struct RecordFields final {
  std::optional<std::string> fleet;
  std::optional<std::string> equipment;
  std::optional<std::uint64_t> spn;
  std::optional<std::uint64_t> raw_value;
  std::optional<std::string> timestamp;
  std::optional<std::uint64_t> sequence;
};

/// Stores a field, rejecting duplicate keys instead of letting the last occurrence win.
template <typename Field, typename Value>
[[nodiscard]] auto store(Field& field, Value&& value) -> bool {
  // Missing value and duplicate key yield the same result: fail on the first mismatch
  // instead of letting the last occurrence win or deferring failure to the end.
  if (field.has_value() || !value.has_value()) {
    return false;
  }

  field = std::forward<Value>(value);
  return true;
}

[[nodiscard]] auto read_field(RecordScanner& scanner, RecordFields& fields) -> bool {
  const auto key = scanner.read_string();

  if (!key.has_value() || !scanner.consume(':')) {
    return false;
  }

  if (*key == "fleet") {
    return store(fields.fleet, scanner.read_string());
  }

  if (*key == "equipment") {
    return store(fields.equipment, scanner.read_string());
  }

  if (*key == "timestamp") {
    return store(fields.timestamp, scanner.read_string());
  }

  if (*key == "spn") {
    return store(fields.spn, scanner.read_unsigned());
  }

  if (*key == "raw_value") {
    return store(fields.raw_value, scanner.read_unsigned());
  }

  if (*key == "sequence") {
    return store(fields.sequence, scanner.read_unsigned());
  }

  // Unknown keys are not ignored: in a format written exclusively by this project, they
  // indicate a version mismatch or tampering, and continuing would publish unvalidated data.
  return false;
}

} // namespace

auto to_mqtt_payload(const domain::Reading& reading) -> std::string {
  return std::format(R"({{"spn":{},"raw_value":{},"timestamp":"{}","sequence":{}}})",
                     reading.spn().value(), reading.raw_value(),
                     domain::format_iso8601_utc(reading.timestamp()), reading.sequence());
}

auto to_journal_record(const domain::Reading& reading) -> std::string {
  // No string escaping needed: `Equipment` only allows `[A-Za-z0-9._-]`, and the timestamp
  // comes from `format_iso8601_utc`. JSON safety follows from domain invariants validated
  // once at construction instead of repeated escaping on every write.
  return std::format(
      R"({{"fleet":"{}","equipment":"{}","spn":{},"raw_value":{},"timestamp":"{}","sequence":{}}})",
      reading.equipment().fleet(), reading.equipment().id(), reading.spn().value(),
      reading.raw_value(), domain::format_iso8601_utc(reading.timestamp()), reading.sequence());
}

auto parse_journal_record(std::string_view record) -> std::optional<domain::Reading> {
  RecordScanner scanner{record};
  RecordFields fields;

  if (!scanner.consume('{')) {
    return std::nullopt;
  }

  if (!read_field(scanner, fields)) {
    return std::nullopt;
  }

  while (scanner.consume(',')) {
    if (!read_field(scanner, fields)) {
      return std::nullopt;
    }
  }

  if (!scanner.consume('}') || !scanner.at_end()) {
    return std::nullopt;
  }

  // Check every field explicitly here rather than in a helper: a separate `has_all_fields()`
  // would obscure the guarantee from the compiler and static analyzers when accessing
  // `.value()` immediately below.
  if (!fields.fleet.has_value() || !fields.equipment.has_value() || !fields.spn.has_value() ||
      !fields.raw_value.has_value() || !fields.timestamp.has_value() ||
      !fields.sequence.has_value()) {
    return std::nullopt;
  }

  const auto timestamp = domain::parse_iso8601_utc(fields.timestamp.value());

  // Sequence zero is reserved for "no sequence issued" by the domain; an on-disk record with
  // `sequence: 0` was never written by this collector and indicates corruption.
  if (!timestamp.has_value() || fields.sequence.value() == 0 ||
      fields.spn.value() > std::numeric_limits<domain::Spn::Value>::max()) {
    return std::nullopt;
  }

  try {
    return domain::Reading{
        domain::Equipment{fields.fleet.value(), fields.equipment.value()},
        domain::Spn{static_cast<domain::Spn::Value>(fields.spn.value())},
        fields.raw_value.value(),
        timestamp.value(),
        fields.sequence.value(),
    };
  } catch (const std::invalid_argument&) {
    // An invalid on-disk identity is the same class of failure as malformed JSON: a corrupt
    // line. Translating to `nullopt` preserves the "bad record does not throw" contract and
    // prevents a single flipped byte from crashing the collector on startup.
    return std::nullopt;
  }
}

} // namespace dauercollect::serialization
