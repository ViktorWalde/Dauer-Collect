#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/acquisition/simulated_reading_source.hpp"
#include "dauercollect/app/collector.hpp"
#include "dauercollect/app/config.hpp"
#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"
#include "dauercollect/platform/logging.hpp"
#include "dauercollect/platform/signal_handling.hpp"
#include "dauercollect/queue/journal_reading_queue.hpp"
#include "dauercollect/uplink/mqtt_reading_publisher.hpp"

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <format>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

#ifdef __linux__
#include "dauercollect/acquisition/socketcan_reading_source.hpp"
#endif

namespace {

using dauercollect::acquisition::CanFrame;
using dauercollect::acquisition::ReadingSource;
using dauercollect::acquisition::SimulatedReadingSource;
using dauercollect::app::Collector;
using dauercollect::app::Config;
using dauercollect::app::SourceKind;
using dauercollect::domain::Equipment;
using dauercollect::domain::SequenceGenerator;
using dauercollect::queue::JournalReadingQueue;
using dauercollect::uplink::MqttReadingPublisher;

namespace platform = dauercollect::platform;

/// Quadros J1939 plausiveis de um motor em regime, para a fonte simulada.
///
/// Valores escolhidos para serem reconheciveis ao olhar o broker: 1500 rpm, 85 graus de
/// arrefecimento, 20 L/h e 75% de combustivel. Um simulador que emitisse zeros passaria
/// nos mesmos testes e nao mostraria nada.
[[nodiscard]] auto demonstration_frames() -> std::vector<CanFrame> {
  return {
      // EEC1 (61444): torque a 25%, rotacao 1500 rpm (12000 * 0,125).
      CanFrame{.identifier = 0x0CF00400U,
               .data = {0xFF, 0x7D, 0x96, 0xE0, 0x2E, 0x00, 0xFF, 0xFF},
               .length = 8},
      // ET1 (65262): arrefecimento 85 C (125 - 40), combustivel 40 C.
      CanFrame{.identifier = 0x18FEEE00U,
               .data = {0x7D, 0x50, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
               .length = 8},
      // LFE (65266): consumo 20 L/h (400 * 0,05).
      CanFrame{.identifier = 0x18FEF200U,
               .data = {0x90, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
               .length = 8},
      // DD (65276): tanque em 75% (187 * 0,4).
      CanFrame{.identifier = 0x18FEFC00U,
               .data = {0xFF, 0xBB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
               .length = 8},
  };
}

/// Fonte escolhida pela configuracao, junto com o numerador que ela usa.
///
/// O numerador vem junto porque precisa ser realimentado com o que a fila duravel
/// recuperou, e a porta `ReadingSource` -- corretamente -- nao expoe esse detalhe.
struct SelectedSource final {
  std::unique_ptr<ReadingSource> source;
  SequenceGenerator* sequences{nullptr};
};

[[nodiscard]] auto make_source(const Config& config, const Equipment& equipment) -> SelectedSource {
  if (config.source == SourceKind::SocketCan) {
#ifdef __linux__
    dauercollect::acquisition::SocketCanReadingSource::Options options{
        .interface_name = config.can_interface,
        .equipment = equipment,
        .frames_per_batch = config.max_readings_per_cycle};
    auto source =
        std::make_unique<dauercollect::acquisition::SocketCanReadingSource>(std::move(options));
    auto* const sequences = &source->sequences();

    return SelectedSource{.source = std::move(source), .sequences = sequences};
#else
    throw std::runtime_error{"fonte socketcan indisponivel: build sem suporte a Linux"};
#endif
  }

  SimulatedReadingSource::Options options{.equipment = equipment,
                                          .frames = demonstration_frames(),
                                          .start = std::chrono::system_clock::now(),
                                          .step = std::chrono::milliseconds{100},
                                          .repeat = true,
                                          .paced = true};
  auto source = std::make_unique<SimulatedReadingSource>(std::move(options));
  auto* const sequences = &source->sequences();

  return SelectedSource{.source = std::move(source), .sequences = sequences};
}

/// Continua a numeracao de onde o processo anterior parou.
///
/// Sem este passo, reiniciar depois de uma queda faria o coletor emitir sequencia 1 de
/// novo para leituras novas, e o consumidor as descartaria como duplicatas de algo que ja
/// tinha recebido -- perda de dado causada justamente pelo mecanismo que existe para
/// evitar perda de dado.
auto restore_sequences(const JournalReadingQueue& queue, SequenceGenerator& sequences) -> void {
  for (const auto& reading : queue.recovered()) {
    sequences.observe(reading.equipment(), reading.sequence());
  }
}

[[nodiscard]] auto run(const Config& config) -> int {
  platform::set_debug_enabled(config.debug);
  platform::install_shutdown_handlers();

  const Equipment equipment{config.fleet, config.equipment};

  JournalReadingQueue queue{JournalReadingQueue::Options{
      .path = config.journal_path,
      .compaction_threshold = JournalReadingQueue::Options{}.compaction_threshold,
      .sync_on_write = config.sync_on_write}};

  if (queue.discarded_on_open() > 0) {
    platform::log_warning(std::format(
        "journal tinha {} byte(s) invalidos no fim e foram descartados: escrita interrompida",
        queue.discarded_on_open()));
  }

  auto selected = make_source(config, equipment);
  restore_sequences(queue, *selected.sequences);

  MqttReadingPublisher publisher{MqttReadingPublisher::Options{.host = config.broker_host,
                                                               .port = config.broker_port,
                                                               .client_id = config.client_id,
                                                               .username = config.username,
                                                               .password = config.password}};

  Collector collector{*selected.source, queue, publisher};

  platform::log_info(std::format("dauercollect iniciado: equipamento={} journal={} broker={}:{} "
                                 "pendentes-recuperados={}",
                                 equipment.topic_name(), config.journal_path.string(),
                                 config.broker_host, config.broker_port, queue.depth()));

  bool uplink_was_down = false;

  for (std::size_t cycle = 0; !platform::shutdown_requested(); ++cycle) {
    if (config.max_cycles > 0 && cycle >= config.max_cycles) {
      break;
    }

    const auto report = collector.run_cycle(config.max_readings_per_cycle);

    // Log por transicao, nao por ciclo. Um aviso a cada 200 ms com o broker fora do ar
    // encheria o journal em minutos e esconderia o momento em que a rede voltou, que e a
    // unica informacao que alguem procura depois.
    if (report.uplink_failed && !uplink_was_down) {
      platform::log_warning(std::format("uplink indisponivel ({}); fila crescendo, backlog={}",
                                        publisher.last_error(), report.backlog));
      uplink_was_down = true;
    } else if (!report.uplink_failed && uplink_was_down) {
      platform::log_info(std::format("uplink restabelecido; backlog={}", report.backlog));
      uplink_was_down = false;
    }

    platform::log_debug(std::format("ciclo={} coletadas={} publicadas={} backlog={}", cycle,
                                    report.collected, report.published, report.backlog));

    // Dormir so quando o ciclo nao teve trabalho. Com backlog para escoar, pausar
    // atrasaria a recuperacao justamente depois de a rede voltar.
    if (report.collected == 0 && report.published == 0) {
      // Ciclo ocioso e exatamente quando o broker deixa de ver trafego nosso e comeca a
      // contar o keep-alive. O ping vai aqui, antes da pausa, para que o silencio do
      // barramento nao vire conexao derrubada -- e ele so faz alguma coisa quando o
      // prazo se aproxima, entao ciclos ociosos curtos nao custam pacote nenhum.
      if (!publisher.keep_alive()) {
        platform::log_debug(std::format("keep-alive falhou ({}); a proxima publicacao reconecta",
                                        publisher.last_error()));
      }

      std::this_thread::sleep_for(config.cycle_interval);
    }
  }

  publisher.disconnect();
  platform::log_info(std::format("dauercollect encerrado; backlog preservado={}", queue.depth()));

  return EXIT_SUCCESS;
}

} // namespace

auto main(int argc, char** argv) -> int {
  // `argv` e um vetor cru de C. Converte-lo para `span` uma unica vez isola a aritmetica
  // de ponteiro na fronteira do programa; do `parse_config` para dentro so existem nomes.
  const auto raw_arguments = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
  const std::vector<std::string_view> arguments{raw_arguments.begin(), raw_arguments.end()};
  const auto parsed = dauercollect::app::parse_config(arguments);

  if (parsed.help_requested) {
    std::cout << parsed.message;
    return EXIT_SUCCESS;
  }

  if (!parsed.config.has_value()) {
    std::cerr << parsed.message << "\n\n" << dauercollect::app::usage_text();
    return EXIT_FAILURE;
  }

  try {
    return run(*parsed.config);
  } catch (const std::exception& error) {
    // Falha de inicializacao (identidade invalida, journal inacessivel, interface CAN
    // inexistente) termina o processo com mensagem em vez de `std::terminate`. Sob
    // systemd, isso vira uma linha legivel no journal e um `Restart=on-failure` util.
    platform::log_error(std::format("falha fatal: {}", error.what()));
    return EXIT_FAILURE;
  }
}
