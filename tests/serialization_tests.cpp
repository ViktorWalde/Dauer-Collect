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
      "payload MQTT deve bater byte a byte com o contrato documentado");
}

auto payload_leaves_identity_to_the_topic(TestRunner& runner) -> void {
  using dauercollect::serialization::to_mqtt_payload;

  const auto payload = to_mqtt_payload(dauercollect::testing::sample_reading(1));

  // Identidade duplicada no corpo e no topico e duas fontes de verdade que podem
  // divergir; o contrato escolhe o topico.
  runner.expect(payload.find("fazenda-norte") == std::string::npos,
                "payload MQTT nao deve repetir a identidade que ja esta no topico");
}

auto journal_record_round_trips(TestRunner& runner) -> void {
  using dauercollect::serialization::parse_journal_record;
  using dauercollect::serialization::to_journal_record;

  const auto original = dauercollect::testing::sample_reading(42);
  const auto parsed = parse_journal_record(to_journal_record(original));

  runner.expect(parsed.has_value() && *parsed == original,
                "registro da fila deve voltar identico, campo a campo");
}

auto journal_record_accepts_whitespace_and_key_order(TestRunner& runner) -> void {
  using dauercollect::serialization::parse_journal_record;

  const auto parsed = parse_journal_record(
      R"( { "sequence" : 42 , "timestamp" : "2026-07-07T12:34:56.789Z" ,
           "raw_value" : 1234 , "spn" : 190 ,
           "equipment" : "colheitadeira-01" , "fleet" : "fazenda-norte" } )");

  runner.expect(parsed.has_value(), "leitor deve aceitar espaco livre e ordem de chaves livre");
  runner.expect(parsed.has_value() && parsed->sequence() == 42U && parsed->raw_value() == 1234U,
                "campos devem ser lidos corretamente fora da ordem de escrita");
}

auto journal_record_rejects_corruption(TestRunner& runner) -> void {
  using dauercollect::serialization::parse_journal_record;

  // Cada linha e uma forma real de corrupcao ou adulteracao. Todas precisam virar
  // `nullopt`: o custo de aceitar uma delas e publicar telemetria inventada.
  const std::array<std::string_view, 13> broken{{
      "",
      "nao e json",
      R"({"fleet":"fazenda-norte"})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z"})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42,"extra":1})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42)",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1.5,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":007,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"ontem","sequence":42})",
      R"({"fleet":"","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"a/b","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"a","fleet":"b","equipment":"c-01","spn":190,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
      R"({"fleet":"fazenda-norte","equipment":"c-01","spn":99999999999,"raw_value":1,"timestamp":"2026-07-07T12:34:56.789Z","sequence":42})",
  }};

  for (const auto& record : broken) {
    runner.expect(!parse_journal_record(record).has_value(),
                  "registro corrompido ou adulterado nao pode virar leitura");
  }
}

auto crc32_matches_the_reference_vector(TestRunner& runner) -> void {
  using dauercollect::platform::crc32;

  // Vetor canonico do CRC-32 (IEEE): a garantia de que a tabela gerada em tempo de
  // compilacao implementa o algoritmo certo, e nao um parecido.
  runner.expect(crc32("123456789") == 0xCBF43926U, "CRC-32 deve bater com o vetor de referencia");
  runner.expect(crc32("") == 0U, "CRC-32 de entrada vazia deve ser zero");
  runner.expect(crc32("dauercollect") != crc32("dauercollecu"), "um byte trocado deve mudar o CRC");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("payload MQTT segue o contrato", payload_follows_the_documented_contract);
  runner.run("payload nao repete a identidade", payload_leaves_identity_to_the_topic);
  runner.run("registro da fila faz ida e volta", journal_record_round_trips);
  runner.run("leitor aceita espaco e ordem livre", journal_record_accepts_whitespace_and_key_order);
  runner.run("leitor recusa registro corrompido", journal_record_rejects_corruption);
  runner.run("crc32 bate com o vetor de referencia", crc32_matches_the_reference_vector);

  return runner.report();
}
