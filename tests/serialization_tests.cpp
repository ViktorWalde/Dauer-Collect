#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/platform/crc32.hpp"
#include "dauercollect/serialization/reading_json.hpp"
#include "support/reading_fixtures.hpp"
#include "support/test_harness.hpp"

#include <array>
#include <string>
#include <string_view>

using dauercollect::testing::TestRunner;

namespace {

auto payload_follows_the_documented_contract(TestRunner& runner) -> void {
  using dauercollect::serialization::to_mqtt_payload;

  const auto reading = dauercollect::domain::Reading{
      dauercollect::testing::sample_equipment(), dauercollect::domain::Spn{190U}, 1234U,
      dauercollect::testing::reference_timestamp(), 42U};

  runner.expect(
      to_mqtt_payload(reading) ==
          R"({"spn":190,"raw_value":1234,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      "MQTT payload must match the documented contract byte-for-byte");
}

auto payload_leaves_identity_to_the_topic(TestRunner& runner) -> void {
  using dauercollect::serialization::to_mqtt_payload;

  const auto payload = to_mqtt_payload(dauercollect::testing::sample_reading(1));

  // Duplicating identity in both body and topic creates two sources of truth that could
  // diverge; the contract puts identity exclusively in the topic.
  runner.expect(payload.find("fazenda-norte") == std::string::npos,
                "MQTT payload must not repeat identity already carried by the topic");
}

auto journal_record_round_trips(TestRunner& runner) -> void {
  using dauercollect::serialization::parse_journal_record;
  using dauercollect::serialization::to_journal_record;

  const auto original = dauercollect::testing::sample_reading(42);
  const auto parsed = parse_journal_record(to_journal_record(original));

  runner.expect(parsed.has_value() && *parsed == original,
                "journal record must round-trip identically across all fields");
}

auto journal_record_accepts_whitespace_and_key_order(TestRunner& runner) -> void {
  using dauercollect::serialization::parse_journal_record;

  const auto parsed = parse_journal_record(
      R"( { "sequence" : 42 , "timestamp" : "2026-07-07T12:34:56.789Z" ,
           "raw_value" : 1234 , "spn" : 190 ,
           "equipment" : "colheitadeira-01" , "fleet" : "fazenda-norte" } )");

  runner.expect(parsed.has_value(), "parser must accept arbitrary whitespace and key order");
  runner.expect(parsed.has_value() && parsed->sequence() == 42U && parsed->raw_value() == 1234U,
                "fields must parse accurately out of canonical write order");
}

auto journal_record_rejects_corruption(TestRunner& runner) -> void {
  using dauercollect::serialization::parse_journal_record;

  // Each line represents a real corruption or tampering pattern. All must return `nullopt`:
  // accepting any of them would publish fabricated telemetry.
  const std::array<std::string_view, 26> broken{{
      "",
      "not json",
      "{123:1}",
      R"({"fleet" "fazenda-norte"})",
      R"({"fleet":"unterminated)",
      R"({"fleet":"a\b","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      "{\"fleet\":\"a\x01b\",\"equipment\":\"c-01\",\"spn\":190,\"raw_value\":1,\"timestamp\":"
      "\"2026-07-07T12:34:56.789Z\",\"sequence\":42}",
      R"({"fleet":"fazenda-norte"})",
      R"({"equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z"})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42,"extra":1})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42)",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42} junk)",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1.5,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1e3,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1E3,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":007,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"yesterday","sequence":42})",
      R"({"fleet":"","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"a/b","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"a","fleet":"b","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":99999999999,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":0})",
  }};

  for (const auto& record : broken) {
    runner.expect(!parse_journal_record(record).has_value(),
                  "corrupted or tampered record must never parse into a reading");
  }
}

auto crc32_matches_the_reference_vector(TestRunner& runner) -> void {
  using dauercollect::platform::crc32;

  // Canonical IEEE CRC-32 test vector: guarantees the compile-time table implements the
  // exact algorithm rather than a lookalike.
  runner.expect(crc32("123456789") == 0xCBF43926U, "CRC-32 must match the reference vector");
  runner.expect(crc32("") == 0U, "CRC-32 of empty input must be zero");
  runner.expect(crc32("dauercollect") != crc32("dauercollecu"),
                "a single flipped byte must change the CRC");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("MQTT payload follows contract", payload_follows_the_documented_contract);
  runner.run("MQTT payload leaves identity to topic", payload_leaves_identity_to_the_topic);
  runner.run("journal record round-trips", journal_record_round_trips);
  runner.run("parser accepts whitespace and arbitrary key order",
             journal_record_accepts_whitespace_and_key_order);
  runner.run("parser rejects corrupted records", journal_record_rejects_corruption);
  runner.run("crc32 matches reference vector", crc32_matches_the_reference_vector);

  return runner.report();
}
