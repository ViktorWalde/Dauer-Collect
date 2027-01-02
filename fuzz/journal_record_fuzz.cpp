// Target: journal JSON record parser (`parse_journal_record`).
//
// The parser reads whatever remains on disk after a crash, so any byte sequence is valid
// test input. Properties:
//   1. never throws or hangs: malformed records yield `nullopt`;
//   2. any accepted record round-trips through the canonical format into an equal reading;
//   3. the canonical format is a fixed point: re-serializing a reparsed reading changes zero
//      bytes.
//
// Property 3 matters for compaction: compaction rewrites the journal from recovered readings,
// and any formatting drift would alter record CRCs even when no data changed.

#include "dauercollect/serialization/reading_json.hpp"
#include "support/fuzz_input.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;
using dauercollect::fuzzing::require_value;

// NOLINTNEXTLINE(readability-identifier-naming): required by the libFuzzer entry-point ABI.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  const auto text = FuzzInput::as_string(std::span{data, size});
  const auto parsed = dauercollect::serialization::parse_journal_record(text);

  if (!parsed.has_value()) {
    return 0;
  }

  const auto canonical = dauercollect::serialization::to_journal_record(*parsed);
  const auto reparsed = dauercollect::serialization::parse_journal_record(canonical);

  const auto& again =
      require_value(reparsed, "accepted record must parse again in its canonical form");
  require(again == *parsed, "canonical round-trip must return the exact same reading");
  require(dauercollect::serialization::to_journal_record(again) == canonical,
          "canonical format must be a fixed point");

  // MQTT payload derives from the same reading and must not throw for any accepted record.
  static_cast<void>(dauercollect::serialization::to_mqtt_payload(*parsed));
  return 0;
}
