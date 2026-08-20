#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/acquisition/simulated_reading_source.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "support/reading_fixtures.hpp"
#include "support/test_harness.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

using dauercollect::acquisition::CanFrame;
using dauercollect::domain::Spn;
using dauercollect::testing::TestRunner;

namespace {

/// EEC1 com prioridade 3, origem 0: rotacao de 1500 rpm e torque em 25%.
[[nodiscard]] auto eec1_frame() -> CanFrame {
  return CanFrame{.identifier = 0x0CF00400U,
                  .data = {0xFF, 0x7D, 0x96, 0xE0, 0x2E, 0x00, 0xFF, 0xFF},
                  .length = 8};
}

[[nodiscard]] auto
raw_value_of(const std::vector<dauercollect::acquisition::DecodedSignal>& signals, Spn spn)
    -> std::optional<std::uint64_t> {
  const auto found =
      std::ranges::find_if(signals, [spn](const auto& signal) { return signal.spn == spn; });

  if (found == signals.end()) {
    return std::nullopt;
  }

  return found->raw_value;
}

auto header_splits_a_broadcast_identifier(TestRunner& runner) -> void {
  const auto header = dauercollect::acquisition::decode_header(0x0CF00400U);

  runner.expect(header.priority == 3U, "prioridade deve sair dos tres bits mais altos");
  runner.expect(header.parameter_group_number == 61444U, "EEC1 deve ser reconhecido como 61444");
  runner.expect(header.source_address == 0x00U, "endereco de origem deve sair do byte baixo");
  runner.expect(!header.destination_address.has_value(), "PGN de difusao (PDU2) nao tem destino");
}

auto header_keeps_destination_out_of_an_addressed_pgn(TestRunner& runner) -> void {
  // PDU1: formato 0xEA (234 < 240), destino 0x21, origem 0x00. O PGN e 0xEA00, e o
  // destino *nao* faz parte dele. Somar o destino ao PGN faria cada par de nos parecer um
  // grupo de parametros diferente, e nenhuma tabela de PGN casaria nunca.
  const auto header = dauercollect::acquisition::decode_header(0x18EA2100U);

  runner.expect(header.parameter_group_number == 0xEA00U,
                "PGN enderecado nao pode incluir o byte de destino");
  runner.expect(header.destination_address == 0x21U, "o byte seguinte deve virar o destino");
  runner.expect(header.source_address == 0x00U, "origem deve continuar no byte baixo");
}

auto header_carries_the_data_page_bits(TestRunner& runner) -> void {
  // Bit de data page ligado (bit 24): o PGN precisa crescer 0x10000, e nao ser ignorado.
  const auto header = dauercollect::acquisition::decode_header(0x19F00400U);

  runner.expect(header.parameter_group_number == 0x1F004U,
                "o bit de pagina deve entrar no PGN montado");
}

auto frame_decodes_the_signals_it_carries(TestRunner& runner) -> void {
  const auto signals = dauercollect::acquisition::decode_frame(eec1_frame());

  runner.expect(signals.size() == 2, "EEC1 deve render os dois SPN suportados");

  // 0x2EE0 == 12000; a 0,125 rpm/bit isso e 1500 rpm. O valor permanece bruto de
  // proposito: escalar aqui perderia a medida original de forma irreversivel.
  runner.expect(raw_value_of(signals, Spn{190U}) == 12000U,
                "rotacao deve ser lida em little-endian, sem escala");
  runner.expect(raw_value_of(signals, Spn{513U}) == 0x96U,
                "torque deve ser lido do byte 3 sem offset");
}

auto byte_order_is_little_endian(TestRunner& runner) -> void {
  // Bytes trocados: 0xE0 0x2E le 12000, e 0x2E 0xE0 le 57390. Ambos "parecem" rotacao
  // plausivel em modulo, e e por isso que a ordem precisa de teste proprio.
  const CanFrame swapped{.identifier = 0x0CF00400U,
                         .data = {0xFF, 0x7D, 0x96, 0x2E, 0xE0, 0x00, 0xFF, 0xFF},
                         .length = 8};
  const auto signals = dauercollect::acquisition::decode_frame(swapped);

  runner.expect(raw_value_of(signals, Spn{190U}) == 57390U,
                "o byte de menor endereco deve ser o menos significativo");
}

auto unavailable_and_error_markers_are_not_measurements(TestRunner& runner) -> void {
  using dauercollect::acquisition::decode_frame;

  // ET1 com arrefecimento marcado como indisponivel (0xFF) e temperatura de combustivel
  // marcada como erro de sensor (0xFE). Publicar esses codigos mandaria 255 e 254 graus
  // para o broker toda vez que faltasse um sensor.
  const CanFrame et1{.identifier = 0x18FEEE00U,
                     .data = {0xFF, 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
                     .length = 8};

  runner.expect(decode_frame(et1).empty(),
                "marcadores de indisponivel e de erro nao podem virar leitura");

  const CanFrame partial{.identifier = 0x18FEEE00U,
                         .data = {0x7D, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
                         .length = 8};
  const auto signals = decode_frame(partial);

  runner.expect(signals.size() == 1 && raw_value_of(signals, Spn{110U}) == 0x7DU,
                "um sensor ausente nao pode descartar os demais do mesmo quadro");
}

auto unknown_pgn_is_ignored_without_error(TestRunner& runner) -> void {
  // Um barramento real tem dezenas de grupos que este coletor nao acompanha. Trata-los
  // como falha encheria o log sem nenhuma acao possivel do outro lado.
  const CanFrame unknown{.identifier = 0x18FF0000U,
                         .data = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08},
                         .length = 8};

  runner.expect(dauercollect::acquisition::decode_frame(unknown).empty(),
                "PGN desconhecido deve render lista vazia, nao erro");
}

auto short_frame_does_not_read_past_its_data(TestRunner& runner) -> void {
  // Quadro de 2 bytes declarando EEC1: o campo de rotacao comeca no byte 3 e nao existe.
  const CanFrame truncated{.identifier = 0x0CF00400U,
                           .data = {0xFF, 0x7D, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
                           .length = 2};

  runner.expect(dauercollect::acquisition::decode_frame(truncated).empty(),
                "campo fora do comprimento declarado nao pode ser lido");
}

auto simulated_source_is_deterministic(TestRunner& runner) -> void {
  using dauercollect::acquisition::SimulatedReadingSource;

  SimulatedReadingSource source{
      SimulatedReadingSource::Options{.equipment = dauercollect::testing::sample_equipment(),
                                      .frames = {eec1_frame()},
                                      .start = dauercollect::testing::reference_timestamp(),
                                      .step = std::chrono::milliseconds{100},
                                      .repeat = false}};

  const auto first = source.next_reading();
  const auto second = source.next_reading();
  const auto third = source.next_reading();

  runner.expect(first.has_value() && second.has_value(),
                "um quadro com dois SPN deve render duas leituras");
  runner.expect(!third.has_value(), "fonte esgotada deve devolver nullopt");

  if (!first.has_value() || !second.has_value()) {
    return;
  }

  runner.expect(first.value().sequence() == 1U && second.value().sequence() == 2U,
                "as leituras devem receber sequencia crescente");
  runner.expect(first.value().timestamp() == dauercollect::testing::reference_timestamp(),
                "o instante deve vir do inicio configurado, nunca do relogio da maquina");
}

auto simulated_source_never_repeats_a_timestamp_when_looping(TestRunner& runner) -> void {
  using dauercollect::acquisition::SimulatedReadingSource;

  SimulatedReadingSource source{
      SimulatedReadingSource::Options{.equipment = dauercollect::testing::sample_equipment(),
                                      .frames = {eec1_frame()},
                                      .start = dauercollect::testing::reference_timestamp(),
                                      .step = std::chrono::milliseconds{100},
                                      .repeat = true}};

  // Duas voltas na mesma lista. Se o instante viesse do indice do quadro, a segunda volta
  // publicaria leitura nova com hora antiga.
  std::vector<dauercollect::domain::Timestamp> seen;

  for (int index = 0; index < 6; ++index) {
    const auto reading = source.next_reading();
    runner.expect(reading.has_value(), "fonte em repeticao nao pode se esgotar");

    if (reading.has_value()) {
      seen.push_back(reading.value().timestamp());
    }
  }

  runner.expect(seen.size() == 6 && seen.front() < seen.back(),
                "o instante deve avancar entre voltas da lista");
}

auto simulated_source_with_no_decodable_frame_ends_instead_of_hanging(TestRunner& runner) -> void {
  using dauercollect::acquisition::SimulatedReadingSource;

  // Repeticao ligada e nenhum quadro decodificavel: procurar o proximo sinal giraria para
  // sempre se a fonte nao decidisse na construcao que nao ha nada a entregar.
  SimulatedReadingSource source{SimulatedReadingSource::Options{
      .equipment = dauercollect::testing::sample_equipment(),
      .frames = {CanFrame{.identifier = 0x18FF0000U, .data = {}, .length = 8}},
      .start = dauercollect::testing::reference_timestamp(),
      .step = std::chrono::milliseconds{100},
      .repeat = true}};

  runner.expect(!source.next_reading().has_value(),
                "lista sem sinal decodificavel deve terminar, e nao travar");
}

auto paced_source_waits_between_frames(TestRunner& runner) -> void {
  using dauercollect::acquisition::SimulatedReadingSource;

  // Passo de uma hora: os dois sinais do primeiro quadro saem na hora, e o quadro
  // seguinte so estaria liberado daqui a uma hora. O teste nao mede tempo -- ele so
  // depende de a maquina levar menos de uma hora para executar quatro chamadas.
  SimulatedReadingSource source{
      SimulatedReadingSource::Options{.equipment = dauercollect::testing::sample_equipment(),
                                      .frames = {eec1_frame(), eec1_frame()},
                                      .start = dauercollect::testing::reference_timestamp(),
                                      .step = std::chrono::hours{1},
                                      .repeat = false,
                                      .paced = true}};

  runner.expect(source.next_reading().has_value(), "o primeiro sinal do quadro sai na hora");
  runner.expect(source.next_reading().has_value(),
                "o segundo sinal do mesmo quadro nao espera: o quadro chegou inteiro");
  runner.expect(!source.next_reading().has_value(),
                "o quadro seguinte deve esperar o intervalo configurado");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("identificador de difusao vira PGN", header_splits_a_broadcast_identifier);
  runner.run("PGN enderecado separa o destino", header_keeps_destination_out_of_an_addressed_pgn);
  runner.run("bit de pagina entra no PGN", header_carries_the_data_page_bits);
  runner.run("quadro rende os sinais que carrega", frame_decodes_the_signals_it_carries);
  runner.run("ordem de bytes e little-endian", byte_order_is_little_endian);
  runner.run("marcador de sensor ausente nao vira medida",
             unavailable_and_error_markers_are_not_measurements);
  runner.run("PGN desconhecido e ignorado", unknown_pgn_is_ignored_without_error);
  runner.run("quadro curto nao le fora dos dados", short_frame_does_not_read_past_its_data);
  runner.run("fonte simulada e deterministica", simulated_source_is_deterministic);
  runner.run("fonte simulada nao repete instante ao dar a volta",
             simulated_source_never_repeats_a_timestamp_when_looping);
  runner.run("fonte simulada com ritmo espera entre quadros", paced_source_waits_between_frames);
  runner.run("fonte simulada sem sinal termina",
             simulated_source_with_no_decodable_frame_ends_instead_of_hanging);

  return runner.report();
}
