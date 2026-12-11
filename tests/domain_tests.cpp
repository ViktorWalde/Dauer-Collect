#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"
#include "support/reading_fixtures.hpp"
#include "support/test_harness.hpp"

#include <chrono>
#include <format>
#include <ratio>
#include <stdexcept>
#include <string_view>

using dauercollect::testing::TestRunner;
using dauercollect::testing::utc_timestamp;

namespace {

auto equipment_keeps_identity(TestRunner& runner) -> void {
  const dauercollect::domain::Equipment equipment{"fazenda-norte", "colheitadeira-01"};

  runner.expect(equipment.fleet() == "fazenda-norte", "fleet deve ser preservada");
  runner.expect(equipment.id() == "colheitadeira-01", "id deve ser preservado");
  runner.expect(equipment.topic_name() == "fazenda-norte/colheitadeira-01",
                "topic_name deve compor fleet/id");
}

auto equipment_rejects_invalid_identity(TestRunner& runner) -> void {
  using dauercollect::domain::Equipment;

  runner.expect_throws<std::invalid_argument>([] { return Equipment{"fazenda-norte", ""}; },
                                              "equipment deve rejeitar id vazio");

  runner.expect_throws<std::invalid_argument>([] { return Equipment{"", "colheitadeira-01"}; },
                                              "equipment deve rejeitar fleet vazia");

  runner.expect_throws<std::invalid_argument>([] { return Equipment{"fazenda-norte", "   "}; },
                                              "equipment deve rejeitar id so com espaco");

  runner.expect_throws<std::invalid_argument>(
      [] { return Equipment{" \t ", "colheitadeira-01"}; },
      "equipment deve rejeitar fleet so com espaco em branco");

  runner.expect_throws<std::invalid_argument>(
      [] { return Equipment{"fazenda/norte", "colheitadeira-01"}; },
      "equipment deve rejeitar separador de topico na fleet");

  runner.expect_throws<std::invalid_argument>(
      [] { return Equipment{"fazenda-norte", "colheitadeira/01"}; },
      "equipment deve rejeitar separador de topico no id");

  // `+` e `#` sao curingas de assinatura MQTT. Um equipamento chamado `#` publicaria em
  // um topico que o broker trata como padrao de busca, nao como destino.
  runner.expect_throws<std::invalid_argument>([] { return Equipment{"fazenda-norte", "colhe+01"}; },
                                              "equipment deve rejeitar curinga MQTT '+'");

  runner.expect_throws<std::invalid_argument>([] { return Equipment{"#", "colheitadeira-01"}; },
                                              "equipment deve rejeitar curinga MQTT '#'");

  runner.expect_throws<std::invalid_argument>(
      [] { return Equipment{"fazenda-norte", "colheitadeira 01"}; },
      "equipment deve rejeitar espaco no meio do id");

  runner.expect_throws<std::invalid_argument>(
      [] { return Equipment{"fazenda\"norte", "colheitadeira-01"}; },
      "equipment deve rejeitar aspas, que quebrariam o registro JSON");
}

auto equipment_orders_by_fleet_then_id(TestRunner& runner) -> void {
  using dauercollect::domain::Equipment;

  runner.expect(Equipment{"fazenda-a", "trator-9"} < Equipment{"fazenda-b", "trator-1"},
                "frota deve ter precedencia sobre id na ordem");
  runner.expect(Equipment{"fazenda-a", "trator-1"} < Equipment{"fazenda-a", "trator-2"},
                "mesma frota deve ordenar por id");
  runner.expect(!(Equipment{"fazenda-a", "trator-1"} < Equipment{"fazenda-a", "trator-1"}),
                "equipamento igual nao pode ser menor que ele mesmo");
}

auto reading_keeps_acquisition_data(TestRunner& runner) -> void {
  using dauercollect::domain::Equipment;
  using dauercollect::domain::Reading;
  using dauercollect::domain::Spn;

  const auto timestamp = std::chrono::system_clock::time_point{std::chrono::seconds{10}};
  const Reading reading{Equipment{"fazenda-norte", "colheitadeira-01"}, Spn{190U}, 1234U, timestamp,
                        42U};

  runner.expect(reading.equipment() == Equipment{"fazenda-norte", "colheitadeira-01"},
                "equipment deve ser preservado");
  runner.expect(reading.spn() == Spn{190U}, "spn deve ser preservado");
  runner.expect(reading.raw_value() == 1234U, "valor bruto deve ser preservado");
  runner.expect(reading.timestamp() == timestamp, "timestamp de aquisicao deve ser preservado");
  runner.expect(reading.sequence() == 42U, "sequencia deve ser preservada");
  runner.expect(reading.mqtt_topic() == "dauer/fazenda-norte/colheitadeira-01",
                "topico MQTT deve seguir contrato");
}

auto reading_compares_every_acquisition_field(TestRunner& runner) -> void {
  using dauercollect::testing::sample_reading;

  runner.expect(sample_reading(7) == sample_reading(7), "leituras identicas devem ser iguais");
  runner.expect(!(sample_reading(7) == sample_reading(8)),
                "sequencia diferente deve tornar as leituras diferentes");
  runner.expect(!(sample_reading(7) == sample_reading(7, "trator-02")),
                "equipamento diferente deve tornar as leituras diferentes");
}

auto timestamp_formats_iso8601_utc(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;

  const auto acquisition =
      utc_timestamp(std::chrono::year{2026} / 7 / 7,
                    std::chrono::hours{12} + std::chrono::minutes{34} + std::chrono::seconds{56} +
                        std::chrono::milliseconds{789});

  runner.expect(format_iso8601_utc(acquisition) == "2026-07-07T12:34:56.789Z",
                "timestamp deve seguir ISO 8601 UTC com milissegundos");
}

auto timestamp_formats_epoch_in_utc(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;

  const auto epoch =
      utc_timestamp(std::chrono::year{1970} / 1 / 1, std::chrono::microseconds::zero());

  runner.expect(format_iso8601_utc(epoch) == "1970-01-01T00:00:00.000Z",
                "epoch deve ser formatada em UTC, nunca no fuso local");
}

auto timestamp_always_shows_three_millisecond_digits(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;

  const auto seven_milliseconds =
      utc_timestamp(std::chrono::year{2026} / 7 / 7, std::chrono::milliseconds{7});

  runner.expect(format_iso8601_utc(seven_milliseconds) == "2026-07-07T00:00:00.007Z",
                "milissegundo deve ter tres digitos, com zero a esquerda");

  const auto whole_second = utc_timestamp(std::chrono::year{2026} / 7 / 7, std::chrono::seconds{5});

  runner.expect(format_iso8601_utc(whole_second) == "2026-07-07T00:00:05.000Z",
                "segundo exato deve manter a parte de milissegundos");
}

auto timestamp_truncates_below_millisecond(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;

  const auto sub_millisecond =
      utc_timestamp(std::chrono::year{2026} / 7 / 7,
                    std::chrono::milliseconds{789} + std::chrono::microseconds{400});

  runner.expect(format_iso8601_utc(sub_millisecond) == "2026-07-07T00:00:00.789Z",
                "resolucao abaixo de milissegundo deve ser truncada, nao arredondada");

  const auto almost_one_millisecond =
      utc_timestamp(std::chrono::year{2026} / 7 / 7, std::chrono::microseconds{999});

  runner.expect(format_iso8601_utc(almost_one_millisecond) == "2026-07-07T00:00:00.000Z",
                "truncar nunca deve adiantar o instante da aquisicao");
}

auto timestamp_reads_back_what_it_wrote(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;
  using dauercollect::domain::parse_iso8601_utc;
  using dauercollect::testing::reference_timestamp;

  const auto original = reference_timestamp();
  const auto text = format_iso8601_utc(original);
  const auto parsed = parse_iso8601_utc(text);

  runner.expect(parsed.has_value() && *parsed == original,
                "ida e volta do timestamp deve preservar o instante");
}

auto timestamp_rejects_anything_outside_the_contract(TestRunner& runner) -> void {
  using dauercollect::domain::parse_iso8601_utc;

  // Cada caso e uma forma de "quase certo" que um parser permissivo aceitaria e
  // transformaria em instante errado, em vez de em registro descartado.
  runner.expect(!parse_iso8601_utc("").has_value(), "texto vazio nao e timestamp");
  runner.expect(!parse_iso8601_utc("2026-07-07T12:34:56Z").has_value(),
                "timestamp sem milissegundos deve ser recusado");
  runner.expect(!parse_iso8601_utc("2026-07-07T12:34:56.789+03:00").has_value(),
                "timestamp com fuso diferente de UTC deve ser recusado");
  runner.expect(!parse_iso8601_utc("2026-07-07T12:34:56.789").has_value(),
                "timestamp sem o sufixo Z deve ser recusado");
  runner.expect(!parse_iso8601_utc("2026-07-07T12:34:56.789Zx").has_value(),
                "lixo depois do sufixo deve ser recusado");
  runner.expect(!parse_iso8601_utc("nao-e-um-timestamp!!").has_value(),
                "texto arbitrario do tamanho certo deve ser recusado");
}

// D-06. O formato aceita anos de 0000 a 9999, mas `Timestamp` so guarda o que cabe na sua
// contagem. Antes da correcao, `0000-01-01T00:00:00.000Z` estourava `int64_t` e voltava como
// `1753-08-29T22:43:41.128Z`: um instante plausivel e falso, que nenhuma checagem posterior
// distinguiria de um verdadeiro.
auto timestamp_never_reads_back_a_different_instant(TestRunner& runner) -> void {
  using dauercollect::domain::format_iso8601_utc;
  using dauercollect::domain::parse_iso8601_utc;
  using dauercollect::domain::Timestamp;

  // A propriedade vale para qualquer biblioteca: recusar e aceitavel, devolver outro
  // instante nao e.
  for (const std::string_view text :
       {"0000-01-01T00:00:00.000Z", "1000-06-15T12:00:00.000Z", "1677-09-21T00:12:43.145Z",
        "2262-04-11T23:47:16.855Z", "9999-12-31T23:59:59.999Z"}) {
    const auto parsed = parse_iso8601_utc(text);

    runner.expect(!parsed.has_value() || format_iso8601_utc(*parsed) == text,
                  std::format("{} nao pode ser lido como outro instante", text));
  }

  // Na libstdc++ o relogio conta nanossegundos em 64 bits; os extremos em milissegundos
  // inteiros sao estes. Outra unidade tem outros extremos, e so a propriedade acima vale.
  if constexpr (std::ratio_equal_v<Timestamp::period, std::nano>) {
    runner.expect(parse_iso8601_utc("1677-09-21T00:12:43.146Z").has_value(),
                  "o primeiro milissegundo representavel deve ser aceito");
    runner.expect(parse_iso8601_utc("2262-04-11T23:47:16.854Z").has_value(),
                  "o ultimo milissegundo representavel deve ser aceito");
    runner.expect(!parse_iso8601_utc("1677-09-21T00:12:43.145Z").has_value(),
                  "um milissegundo antes do primeiro representavel deve ser recusado");
    runner.expect(!parse_iso8601_utc("2262-04-11T23:47:16.855Z").has_value(),
                  "um milissegundo depois do ultimo representavel deve ser recusado");
  }
}

auto sequence_starts_at_one_and_never_repeats(TestRunner& runner) -> void {
  dauercollect::domain::SequenceGenerator sequences;
  const auto equipment = dauercollect::testing::sample_equipment();

  runner.expect(!sequences.last_issued(equipment).has_value(),
                "equipamento novo nao deve ter sequencia anterior");
  runner.expect(sequences.next(equipment) == 1U, "primeira sequencia deve ser 1");
  runner.expect(sequences.next(equipment) == 2U, "sequencia deve avancar de um em um");
  runner.expect(sequences.last_issued(equipment) == 2U,
                "last_issued deve refletir a ultima emitida");
}

auto sequence_counts_each_equipment_separately(TestRunner& runner) -> void {
  using dauercollect::testing::sample_equipment;

  dauercollect::domain::SequenceGenerator sequences;
  const auto harvester = sample_equipment("colheitadeira-01");
  const auto tractor = sample_equipment("trator-02");

  runner.expect(sequences.next(harvester) == 1U, "primeiro equipamento comeca em 1");
  runner.expect(sequences.next(tractor) == 1U,
                "segundo equipamento tambem comeca em 1, com contador proprio");
  runner.expect(sequences.next(harvester) == 2U,
                "avanco de um equipamento nao pode consumir a numeracao do outro");
}

auto sequence_resumes_after_observing_recovered_readings(TestRunner& runner) -> void {
  dauercollect::domain::SequenceGenerator sequences;
  const auto equipment = dauercollect::testing::sample_equipment();

  // E o cenario do reinicio: a fila duravel devolve o que ficou pendente, e a numeracao
  // precisa continuar depois do maior valor ja gravado.
  sequences.observe(equipment, 41U);
  runner.expect(sequences.next(equipment) == 42U,
                "numeracao deve continuar depois da maior sequencia recuperada");

  sequences.observe(equipment, 10U);
  runner.expect(sequences.next(equipment) == 43U,
                "sequencia antiga observada depois nao pode fazer o contador retroceder");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("equipment preserva identidade", equipment_keeps_identity);
  runner.run("equipment recusa identidade invalida", equipment_rejects_invalid_identity);
  runner.run("reading preserva dados de aquisicao", reading_keeps_acquisition_data);
  runner.run("timestamp formata ISO 8601 UTC", timestamp_formats_iso8601_utc);
  runner.run("timestamp formata epoch em UTC", timestamp_formats_epoch_in_utc);
  runner.run("timestamp mostra tres digitos de milissegundo",
             timestamp_always_shows_three_millisecond_digits);
  runner.run("timestamp trunca abaixo de milissegundo", timestamp_truncates_below_millisecond);
  runner.run("equipment ordena por frota e depois id", equipment_orders_by_fleet_then_id);
  runner.run("reading compara todos os campos", reading_compares_every_acquisition_field);
  runner.run("timestamp volta identico do texto", timestamp_reads_back_what_it_wrote);
  runner.run("timestamp recusa formato fora do contrato",
             timestamp_rejects_anything_outside_the_contract);
  runner.run("timestamp nunca volta como outro instante (D-06)",
             timestamp_never_reads_back_a_different_instant);
  runner.run("sequencia comeca em 1 e nao repete", sequence_starts_at_one_and_never_repeats);
  runner.run("sequencia e independente por equipamento", sequence_counts_each_equipment_separately);
  runner.run("sequencia retoma apos recuperar pendentes",
             sequence_resumes_after_observing_recovered_readings);

  return runner.report();
}
