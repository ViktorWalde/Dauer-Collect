#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"
#include "support/reading_fixtures.hpp"
#include "support/test_harness.hpp"

#include <chrono>
#include <cstdint>
#include <format>
#include <limits>
#include <ratio>
#include <stdexcept>
#include <string_view>

using dauercollect::testing::TestRunner;
using dauercollect::testing::utc_timestamp;

namespace {

auto equipment_keeps_identity(TestRunner& runner) -> void {
  const dauercollect::domain::Equipment equipment{"fazenda-norte", "colheitadeira-01"};

  runner.expect(equipment.fleet() == "fazenda-norte", "fleet must be preserved");
  runner.expect(equipment.id() == "colheitadeira-01", "id must be preserved");
  runner.expect(equipment.topic_name() == "fazenda-norte/colheitadeira-01",
                "topic_name must compose fleet/id");
}

auto equipment_rejects_invalid_identity(TestRunner& runner) -> void {
  using dauercollect::domain::Equipment;

  runner.expect_throws<std::invalid_argument>([] { return Equipment{"fazenda-norte", ""}; },
                                              "equipment must reject empty id");

  runner.expect_throws<std::invalid_argument>([] { return Equipment{"", "colheitadeira-01"}; },
                                              "equipment must reject empty fleet");

  runner.expect_throws<std::invalid_argument>([] { return Equipment{"fazenda-norte", "   "}; },
                                              "equipment must reject whitespace-only id");

  runner.expect_throws<std::invalid_argument>([] { return Equipment{" \t ", "colheitadeira-01"}; },
                                              "equipment must reject whitespace-only fleet");

  runner.expect_throws<std::invalid_argument>(
      [] { return Equipment{"fazenda/norte", "colheitadeira-01"}; },
      "equipment must reject topic separator in fleet");

  runner.expect_throws<std::invalid_argument>(
      [] { return Equipment{"fazenda-norte", "colheitadeira/01"}; },
      "equipment must reject topic separator in id");

  // `+` and `#` are MQTT subscription wildcards. An equipment named `#` would publish to a
  // topic pattern rather than a concrete destination.
  runner.expect_throws<std::invalid_argument>([] { return Equipment{"fazenda-norte", "colhe+01"}; },
                                              "equipment must reject MQTT wildcard '+'");

  runner.expect_throws<std::invalid_argument>([] { return Equipment{"#", "colheitadeira-01"}; },
                                              "equipment must reject MQTT wildcard '#'");

  runner.expect_throws<std::invalid_argument>(
      [] { return Equipment{"fazenda-norte", "colheitadeira 01"}; },
      "equipment must reject spaces inside id");

  runner.expect_throws<std::invalid_argument>(
      [] { return Equipment{"fazenda\"norte", "colheitadeira-01"}; },
      "equipment must reject quotes, which would break JSON records");
}

auto equipment_orders_by_fleet_then_id(TestRunner& runner) -> void {
  using dauercollect::domain::Equipment;

  runner.expect(Equipment{"fazenda-a", "trator-9"} < Equipment{"fazenda-b", "trator-1"},
                "fleet must take precedence over id in ordering");
  runner.expect(Equipment{"fazenda-a", "trator-1"} < Equipment{"fazenda-a", "trator-2"},
                "same fleet must order by id");
  runner.expect(!(Equipment{"fazenda-a", "trator-1"} < Equipment{"fazenda-a", "trator-1"}),
                "equal equipment must not be less than itself");
}

auto reading_keeps_acquisition_data(TestRunner& runner) -> void {
  using dauercollect::domain::Equipment;
  using dauercollect::domain::Reading;
  using dauercollect::domain::Spn;

  const auto timestamp = std::chrono::system_clock::time_point{std::chrono::seconds{10}};
  const Reading reading{Equipment{"fazenda-norte", "colheitadeira-01"}, Spn{190U}, 1234U, timestamp,
                        42U};

  runner.expect(reading.equipment() == Equipment{"fazenda-norte", "colheitadeira-01"},
                "equipment must be preserved");
  runner.expect(reading.spn() == Spn{190U}, "spn must be preserved");
  runner.expect(reading.raw_value() == 1234U, "raw value must be preserved");
  runner.expect(reading.timestamp() == timestamp, "acquisition timestamp must be preserved");
  runner.expect(reading.sequence() == 42U, "sequence must be preserved");
  runner.expect(reading.mqtt_topic() == "dauer/fazenda-norte/colheitadeira-01",
                "MQTT topic must follow contract");
}

auto reading_compares_every_acquisition_field(TestRunner& runner) -> void {
  using dauercollect::domain::Reading;
  using dauercollect::domain::Spn;
  using dauercollect::testing::reference_timestamp;
  using dauercollect::testing::sample_equipment;
  using dauercollect::testing::sample_reading;

  const auto base = sample_reading(7);
  runner.expect(base == sample_reading(7), "identical readings must compare equal");
  runner.expect(!(base == sample_reading(8)), "different sequence must make readings unequal");
  runner.expect(!(base == sample_reading(7, "trator-02")),
                "different equipment must make readings unequal");
  runner.expect(!(base == Reading{sample_equipment(), Spn{110U}, base.raw_value(), base.timestamp(),
                                  base.sequence()}),
                "different SPN must make readings unequal");
  runner.expect(!(base == Reading{sample_equipment(), base.spn(), base.raw_value() + 1U,
                                  base.timestamp(), base.sequence()}),
                "different raw_value must make readings unequal");
  runner.expect(
      !(base == Reading{sample_equipment(), base.spn(), base.raw_value(),
                        reference_timestamp() + std::chrono::seconds{1}, base.sequence()}),
      "different timestamp must make readings unequal");
}

auto timestamp_formats_iso8601_utc(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;

  const auto acquisition =
      utc_timestamp(std::chrono::year{2026} / 7 / 7,
                    std::chrono::hours{12} + std::chrono::minutes{34} + std::chrono::seconds{56} +
                        std::chrono::milliseconds{789});

  runner.expect(format_iso8601_utc(acquisition) == "2026-07-07T12:34:56.789Z",
                "timestamp must follow ISO 8601 UTC with milliseconds");
}

auto timestamp_formats_epoch_in_utc(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;

  const auto epoch =
      utc_timestamp(std::chrono::year{1970} / 1 / 1, std::chrono::microseconds::zero());

  runner.expect(format_iso8601_utc(epoch) == "1970-01-01T00:00:00.000Z",
                "epoch must be formatted in UTC, never local timezone");
}

auto timestamp_always_shows_three_millisecond_digits(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;

  const auto seven_milliseconds =
      utc_timestamp(std::chrono::year{2026} / 7 / 7, std::chrono::milliseconds{7});

  runner.expect(format_iso8601_utc(seven_milliseconds) == "2026-07-07T00:00:00.007Z",
                "milliseconds must have three zero-padded digits");

  const auto whole_second = utc_timestamp(std::chrono::year{2026} / 7 / 7, std::chrono::seconds{5});

  runner.expect(format_iso8601_utc(whole_second) == "2026-07-07T00:00:05.000Z",
                "whole second must retain the millisecond component");
}

auto timestamp_truncates_below_millisecond(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;

  const auto sub_millisecond =
      utc_timestamp(std::chrono::year{2026} / 7 / 7,
                    std::chrono::milliseconds{789} + std::chrono::microseconds{400});

  runner.expect(format_iso8601_utc(sub_millisecond) == "2026-07-07T00:00:00.789Z",
                "sub-millisecond resolution must be truncated, not rounded");

  const auto almost_one_millisecond =
      utc_timestamp(std::chrono::year{2026} / 7 / 7, std::chrono::microseconds{999});

  runner.expect(format_iso8601_utc(almost_one_millisecond) == "2026-07-07T00:00:00.000Z",
                "truncation must never advance the acquisition instant");
}

auto timestamp_reads_back_what_it_wrote(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;
  using dauercollect::domain::parse_iso8601_utc;
  using dauercollect::testing::reference_timestamp;

  const auto original = reference_timestamp();
  const auto text = format_iso8601_utc(original);
  const auto parsed = parse_iso8601_utc(text);

  runner.expect(parsed.has_value() && *parsed == original,
                "timestamp round-trip must preserve the exact instant");
}

auto timestamp_rejects_anything_outside_the_contract(TestRunner& runner) -> void {
  using dauercollect::domain::parse_iso8601_utc;

  // Each case is a "nearly valid" string that a permissive parser would accept and turn into
  // a wrong timestamp instead of a rejected record.
  runner.expect(!parse_iso8601_utc("").has_value(), "empty text is not a timestamp");
  runner.expect(!parse_iso8601_utc("2026-07-07T12:34:56Z").has_value(),
                "timestamp without milliseconds must be rejected");
  runner.expect(!parse_iso8601_utc("2026-07-07T12:34:56.789+03:00").has_value(),
                "timestamp with non-UTC offset must be rejected");
  runner.expect(!parse_iso8601_utc("2026-07-07T12:34:56.789").has_value(),
                "timestamp without trailing Z must be rejected");
  runner.expect(!parse_iso8601_utc("2026-07-07T12:34:56.789Zx").has_value(),
                "trailing garbage after Z must be rejected");
  runner.expect(!parse_iso8601_utc("not-a-valid-timestamp!!!").has_value(),
                "arbitrary text of the right length must be rejected");
}

// D-06. The format permits years 0000..9999, but `Timestamp` only holds what fits in its
// tick count. Before the fix, `0000-01-01T00:00:00.000Z` overflowed `int64_t` and came back
// as `1753-08-29T22:43:41.128Z`: a plausible yet fabricated instant that no downstream check
// could distinguish from a real one.
auto timestamp_never_reads_back_a_different_instant(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;
  using dauercollect::domain::parse_iso8601_utc;
  using dauercollect::domain::Timestamp;

  // This property holds for any standard library: rejecting is fine, returning a different
  // instant is not.
  for (const std::string_view text :
       {"0000-01-01T00:00:00.000Z", "1000-06-15T12:00:00.000Z", "1677-09-21T00:12:43.145Z",
        "2262-04-11T23:47:16.855Z", "9999-12-31T23:59:59.999Z"}) {
    const auto parsed = parse_iso8601_utc(text);

    runner.expect(!parsed.has_value() || format_iso8601_utc(*parsed) == text,
                  std::format("{} must never parse as a different instant", text));
  }

  // On libstdc++ the clock counts 64-bit nanoseconds; the exact whole-millisecond bounds are
  // these. Other clock periods have different bounds, where only the property above holds.
  if constexpr (std::ratio_equal_v<Timestamp::period, std::nano>) {
    runner.expect(parse_iso8601_utc("1677-09-21T00:12:43.146Z").has_value(),
                  "first representable millisecond must be accepted");
    runner.expect(parse_iso8601_utc("2262-04-11T23:47:16.854Z").has_value(),
                  "last representable millisecond must be accepted");
    runner.expect(!parse_iso8601_utc("1677-09-21T00:12:43.145Z").has_value(),
                  "one millisecond before the minimum representable must be rejected");
    runner.expect(!parse_iso8601_utc("2262-04-11T23:47:16.855Z").has_value(),
                  "one millisecond after the maximum representable must be rejected");
  }
}

auto sequence_starts_at_one_and_never_repeats(TestRunner& runner) -> void {
  dauercollect::domain::SequenceGenerator sequences;
  const auto equipment = dauercollect::testing::sample_equipment();

  runner.expect(!sequences.last_issued(equipment).has_value(),
                "new equipment must have no prior sequence");
  runner.expect(sequences.next(equipment) == 1U, "first sequence must be 1");
  runner.expect(sequences.next(equipment) == 2U, "sequence must increment by one");
  runner.expect(sequences.last_issued(equipment) == 2U,
                "last_issued must reflect the last emitted sequence");
}

auto sequence_counts_each_equipment_separately(TestRunner& runner) -> void {
  using dauercollect::testing::sample_equipment;

  dauercollect::domain::SequenceGenerator sequences;
  const auto harvester = sample_equipment("colheitadeira-01");
  const auto tractor = sample_equipment("trator-02");

  runner.expect(sequences.next(harvester) == 1U, "first equipment starts at 1");
  runner.expect(sequences.next(tractor) == 1U,
                "second equipment also starts at 1 with its own counter");
  runner.expect(sequences.next(harvester) == 2U,
                "advancing one equipment must not consume another's sequence");
}

auto sequence_resumes_after_observing_recovered_readings(TestRunner& runner) -> void {
  dauercollect::domain::SequenceGenerator sequences;
  const auto equipment = dauercollect::testing::sample_equipment();

  // Restart scenario: the durable queue returns pending records, and numbering must continue
  // strictly above the highest persisted sequence.
  sequences.observe(equipment, 41U);
  runner.expect(sequences.next(equipment) == 42U,
                "numbering must resume after the highest recovered sequence");

  sequences.observe(equipment, 10U);
  runner.expect(sequences.next(equipment) == 43U,
                "observing an older sequence later must not move the counter backward");
}

// N-09: in-memory sub-milliseconds were dropped when writing to the journal, breaking
// `in_memory_reading == recovered_reading`.
auto reading_normalizes_timestamp_to_millisecond_precision(TestRunner& runner) -> void {
  using dauercollect::domain::Reading;
  using dauercollect::domain::Spn;

  const auto sub_ms =
      utc_timestamp(std::chrono::year{2026} / 7 / 7,
                    std::chrono::milliseconds{789} + std::chrono::microseconds{654});
  const auto floored =
      utc_timestamp(std::chrono::year{2026} / 7 / 7, std::chrono::milliseconds{789});

  const Reading reading{dauercollect::testing::sample_equipment(), Spn{190U}, 1200U, sub_ms, 1U};
  runner.expect(reading.timestamp() == floored,
                "Reading must floor timestamps to millisecond precision (N-09)");

  constexpr auto earliest =
      std::chrono::ceil<std::chrono::milliseconds>(dauercollect::domain::Timestamp::min());
  const Reading clamped{dauercollect::testing::sample_equipment(), Spn{190U}, 1U,
                        dauercollect::domain::Timestamp::min(), 2U};
  runner.expect(clamped.timestamp() == earliest,
                "Reading with Timestamp::min() must clamp without underflow");
}

// N-09: `observe(..., UINT64_MAX)` followed by `next()` used to wrap silently to 0.
auto sequence_refuses_overflow_instead_of_wrapping_to_zero(TestRunner& runner) -> void {
  dauercollect::domain::SequenceGenerator sequences;
  const auto equipment = dauercollect::testing::sample_equipment();

  sequences.observe(equipment, std::numeric_limits<std::uint64_t>::max());

  runner.expect_throws<std::overflow_error>(
      [&] { static_cast<void>(sequences.next(equipment)); },
      "sequence at 64-bit limit must refuse to advance instead of wrapping to zero (N-09)");
}

// N-09: direct parser without `istringstream` or locale dependence enforces strict calendar rules.
auto timestamp_parser_validates_calendar_and_separators_strictly(TestRunner& runner) -> void {
  using dauercollect::domain::parse_iso8601_utc;

  runner.expect(parse_iso8601_utc("2024-02-29T23:59:59.999Z").has_value(),
                "valid leap day must be accepted");

  for (const std::string_view bad : {
           "2025-02-29T00:00:00.000Z", "2026/07-07T12:34:56.789Z", "2026-07/07T12:34:56.789Z",
           "2026-07-07 12:34:56.789Z", "2026-07-07T12-34:56.789Z", "2026-07-07T12:34-56.789Z",
           "2026-07-07T12:34:56,789Z", "2026-07-07T12:34:56.789z", "202a-07-07T12:34:56.789Z",
           "2026-0a-07T12:34:56.789Z", "2026-07-0aT12:34:56.789Z", "2026-07-07T1a:34:56.789Z",
           "2026-07-07T12:3a:56.789Z", "2026-07-07T12:34:5a.789Z", "2026-07-07T12:34:56.78aZ",
           "2026-07-07T24:00:00.000Z", "2026-07-07T12:60:00.000Z", "2026-07-07T23:59:60.000Z",
           "+026-07-07T00:00:00.000Z",
       }) {
    runner.expect(!parse_iso8601_utc(bad).has_value(),
                  std::format("invalid timestamp '{}' must be rejected (N-09)", bad));
  }
}

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("equipment preserves identity", equipment_keeps_identity);
  runner.run("equipment rejects invalid identity", equipment_rejects_invalid_identity);
  runner.run("reading preserves acquisition data", reading_keeps_acquisition_data);
  runner.run("reading normalizes timestamp to milliseconds (N-09)",
             reading_normalizes_timestamp_to_millisecond_precision);
  runner.run("timestamp formats ISO 8601 UTC", timestamp_formats_iso8601_utc);
  runner.run("timestamp formats epoch in UTC", timestamp_formats_epoch_in_utc);
  runner.run("timestamp shows three millisecond digits",
             timestamp_always_shows_three_millisecond_digits);
  runner.run("timestamp truncates below millisecond", timestamp_truncates_below_millisecond);
  runner.run("equipment orders by fleet then id", equipment_orders_by_fleet_then_id);
  runner.run("reading compares every field", reading_compares_every_acquisition_field);
  runner.run("timestamp round-trips identically", timestamp_reads_back_what_it_wrote);
  runner.run("timestamp rejects formats outside contract",
             timestamp_rejects_anything_outside_the_contract);
  runner.run("timestamp validates calendar and separators without locale (N-09)",
             timestamp_parser_validates_calendar_and_separators_strictly);
  runner.run("timestamp never parses as a different instant (D-06)",
             timestamp_never_reads_back_a_different_instant);
  runner.run("sequence starts at 1 and never repeats", sequence_starts_at_one_and_never_repeats);
  runner.run("sequence is independent per equipment", sequence_counts_each_equipment_separately);
  runner.run("sequence resumes after recovering pending readings",
             sequence_resumes_after_observing_recovered_readings);
  runner.run("sequence refuses overflow at UINT64_MAX (N-09)",
             sequence_refuses_overflow_instead_of_wrapping_to_zero);

  return runner.report();
}
