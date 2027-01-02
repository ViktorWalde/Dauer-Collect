// Target: round-trip of arbitrary valid `Reading` objects through the journal format and
// ISO 8601 timestamps.
//
// Opposite direction of `journal_record_fuzz`: there the fuzzer invents text and the parser
// judges it; here the fuzzer builds valid domain readings and requires the queue format to
// read them back losslessly. This is the executable form of invariant 1 -- every accepted
// reading must recover from disk -- at the wire-format level: a reading that can be written
// but not parsed back would cause replay to truncate it along with everything after it.
//
// Properties:
//   1. parse_journal_record(to_journal_record(r)) == r for every contract-valid reading;
//   2. any text accepted by parse_iso8601_utc matches format_iso8601_utc(*parsed) verbatim
//      (no alternative spellings accepted);
//   3. format_iso8601_utc and parse_iso8601_utc are exact inverses across the contract range.
//
// Timestamp contract: whole milliseconds within `Timestamp`'s representable range. On
// libstdc++, `system_clock` counts 64-bit nanoseconds from 1677-09-21 through 2262-04-11;
// outside that range, `parse_iso8601_utc` must reject (formerly signed overflow).

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"
#include "dauercollect/serialization/reading_json.hpp"
#include "support/fuzz_input.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;
using dauercollect::fuzzing::require_value;

namespace {

constexpr std::string_view identity_alphabet =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";

/// Always-valid identity component: input bytes select characters from the allowed alphabet.
[[nodiscard]] auto take_identity(FuzzInput& input) -> std::string {
  auto raw = input.take_short_string(64);
  std::string identity;

  for (const char character : raw) {
    identity.push_back(
        identity_alphabet[static_cast<unsigned char>(character) % identity_alphabet.size()]);
  }

  return identity.empty() ? std::string{"x"} : identity;
}

/// Epoch milliseconds for the contract bounds.
[[nodiscard]] auto contract_bounds() -> std::array<std::int64_t, 2> {
  using dauercollect::domain::Timestamp;
  const auto first = std::chrono::ceil<std::chrono::milliseconds>(Timestamp::min());
  const auto last = std::chrono::floor<std::chrono::milliseconds>(Timestamp::max());
  return {first.time_since_epoch().count(), last.time_since_epoch().count()};
}

[[nodiscard]] auto take_contract_timestamp(FuzzInput& input) -> dauercollect::domain::Timestamp {
  static const auto bounds = contract_bounds();
  const auto span = static_cast<std::uint64_t>(bounds[1] - bounds[0]) + 1U;
  const auto offset = static_cast<std::int64_t>(input.take_integral<std::uint64_t>() % span);
  return dauercollect::domain::Timestamp{std::chrono::milliseconds{bounds[0] + offset}};
}

auto check_text_is_canonical(std::string_view text) -> void {
  const auto parsed = dauercollect::domain::parse_iso8601_utc(text);

  if (parsed.has_value()) {
    require(dauercollect::domain::format_iso8601_utc(*parsed) == text,
            "parse_iso8601_utc must only accept the exact spelling produced by format_iso8601_utc");
  }
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): required by the libFuzzer entry-point ABI.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  FuzzInput input{std::span{data, size}};

  const dauercollect::domain::Equipment equipment{take_identity(input), take_identity(input)};
  const dauercollect::domain::Spn spn{input.take_integral<std::uint32_t>()};
  const auto raw_value = input.take_integral<std::uint64_t>();
  const auto timestamp = take_contract_timestamp(input);
  const auto raw_sequence = input.take_integral<std::uint64_t>();
  // Sequence zero is reserved for "none issued" in the domain contract (N-09).
  const auto sequence = raw_sequence == 0 ? 1U : raw_sequence;

  const auto formatted = dauercollect::domain::format_iso8601_utc(timestamp);
  const auto reparsed_time = dauercollect::domain::parse_iso8601_utc(formatted);
  require(reparsed_time.has_value() && *reparsed_time == timestamp,
          "contract timestamp must round-trip identically through ISO 8601");

  const dauercollect::domain::Reading reading{equipment, spn, raw_value, timestamp, sequence};
  const auto record = dauercollect::serialization::to_journal_record(reading);
  const auto restored = dauercollect::serialization::parse_journal_record(record);
  const auto& reread =
      require_value(restored, "contract reading written to journal must parse back");
  require(reread == reading, "reading parsed back from journal must equal original");

  // Feed remaining bytes as free-form timestamp text to exercise rejection of non-canonical
  // spellings.
  check_text_is_canonical(input.take_remaining_string());
  return 0;
}
