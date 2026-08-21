#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/app/collector.hpp"
#include "dauercollect/app/config.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/queue/in_memory_reading_queue.hpp"
#include "dauercollect/uplink/reading_publisher.hpp"
#include "support/reading_fixtures.hpp"
#include "support/test_harness.hpp"

#include <chrono>
#include <cstddef>
#include <deque>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

using dauercollect::app::Collector;
using dauercollect::domain::Reading;
using dauercollect::testing::sample_reading;
using dauercollect::testing::TestRunner;

namespace {

/// Fonte controlada por teste: entrega exatamente o que foi preparado, e depois nada.
class ScriptedSource final : public dauercollect::acquisition::ReadingSource {
public:
  auto add(Reading reading) -> void { queued_.push_back(std::move(reading)); }

  [[nodiscard]] auto next_reading() -> std::optional<Reading> override {
    if (queued_.empty()) {
      return std::nullopt;
    }

    auto reading = queued_.front();
    queued_.pop_front();
    return reading;
  }

private:
  std::deque<Reading> queued_;
};

/// Publicador que o teste liga e desliga, registrando tudo que foi aceito.
///
/// E o duble que torna o cenario central verificavel sem rede: "broker fora do ar" vira
/// uma linha de teste, e nao um broker que alguem precisa lembrar de derrubar.
class ControllablePublisher final : public dauercollect::uplink::ReadingPublisher {
public:
  auto set_online(bool online) noexcept -> void { online_ = online; }

  [[nodiscard]] auto publish(const Reading& reading) -> bool override {
    ++attempts_;

    if (!online_) {
      return false;
    }

    accepted_.push_back(reading);
    return true;
  }

  [[nodiscard]] auto accepted() const -> const std::vector<Reading>& { return accepted_; }
  [[nodiscard]] auto attempts() const noexcept -> std::size_t { return attempts_; }

private:
  bool online_{true};
  std::size_t attempts_{0};
  std::vector<Reading> accepted_;
};

auto cycle_moves_readings_from_source_to_broker(TestRunner& runner) -> void {
  ScriptedSource source;
  dauercollect::queue::InMemoryReadingQueue queue;
  ControllablePublisher publisher;
  Collector collector{source, queue, publisher};

  source.add(sample_reading(1));
  source.add(sample_reading(2));

  const auto report = collector.run_cycle(10);

  runner.expect(report.collected == 2, "o ciclo deve coletar tudo que a fonte tinha");
  runner.expect(report.published == 2, "o ciclo deve publicar tudo que coletou");
  runner.expect(report.backlog == 0, "a fila deve terminar vazia com o uplink no ar");
  runner.expect(!report.uplink_failed, "uplink no ar nao pode ser reportado como falha");
  runner.expect(publisher.accepted().size() == 2, "o broker deve ter recebido as duas leituras");
}

auto nothing_is_acknowledged_before_the_broker_confirms(TestRunner& runner) -> void {
  ScriptedSource source;
  dauercollect::queue::InMemoryReadingQueue queue;
  ControllablePublisher publisher;
  Collector collector{source, queue, publisher};

  publisher.set_online(false);
  source.add(sample_reading(1));
  source.add(sample_reading(2));

  const auto report = collector.run_cycle(10);

  // Este e o invariante que da razao de ser ao projeto: broker fora do ar aumenta a fila,
  // nunca descarta leitura e nunca derruba o processo.
  runner.expect(report.collected == 2, "coletar nao pode depender do uplink");
  runner.expect(report.published == 0, "nada pode ser publicado com o broker fora do ar");
  runner.expect(report.uplink_failed, "a falha de uplink deve ser reportada");
  runner.expect(report.backlog == 2, "as leituras devem permanecer na fila");
  runner.expect(queue.peek() == sample_reading(1), "a mais antiga deve continuar na frente");
}

auto a_failed_publish_stops_the_cycle_instead_of_skipping_ahead(TestRunner& runner) -> void {
  ScriptedSource source;
  dauercollect::queue::InMemoryReadingQueue queue;
  ControllablePublisher publisher;
  Collector collector{source, queue, publisher};

  publisher.set_online(false);

  for (Reading::Sequence sequence = 1; sequence <= 5; ++sequence) {
    source.add(sample_reading(sequence));
  }

  const auto report = collector.run_cycle(10);

  // Uma tentativa, nao cinco. Insistir na fila inteira a cada ciclo com o broker fora do
  // ar gastaria um timeout de rede por leitura e travaria a aquisicao.
  runner.expect(publisher.attempts() == 1, "a falha deve interromper o ciclo apos uma tentativa");
  runner.expect(report.backlog == 5, "todas as leituras devem continuar pendentes");
}

auto the_backlog_drains_in_order_when_the_broker_returns(TestRunner& runner) -> void {
  ScriptedSource source;
  dauercollect::queue::InMemoryReadingQueue queue;
  ControllablePublisher publisher;
  Collector collector{source, queue, publisher};

  publisher.set_online(false);

  for (Reading::Sequence sequence = 1; sequence <= 4; ++sequence) {
    source.add(sample_reading(sequence));
  }

  static_cast<void>(collector.run_cycle(10));

  publisher.set_online(true);
  const auto recovery = collector.run_cycle(10);

  runner.expect(recovery.published == 4, "o backlog inteiro deve escoar quando a rede volta");
  runner.expect(recovery.backlog == 0, "a fila deve terminar vazia depois da recuperacao");

  const auto& accepted = publisher.accepted();
  bool in_order = accepted.size() == 4;

  for (std::size_t index = 0; in_order && index < accepted.size(); ++index) {
    in_order = accepted[index].sequence() == index + 1;
  }

  runner.expect(in_order, "a ordem por equipamento deve ser preservada na recuperacao");
}

auto the_per_cycle_ceiling_is_respected(TestRunner& runner) -> void {
  ScriptedSource source;
  dauercollect::queue::InMemoryReadingQueue queue;
  ControllablePublisher publisher;
  Collector collector{source, queue, publisher};

  for (Reading::Sequence sequence = 1; sequence <= 10; ++sequence) {
    source.add(sample_reading(sequence));
  }

  // Sem teto, uma fonte sempre pronta prenderia o ciclo e o coletor nunca publicaria.
  const auto report = collector.run_cycle(3);

  runner.expect(report.collected == 3, "a coleta deve parar no teto do ciclo");
  runner.expect(report.published == 3, "a publicacao deve parar no mesmo teto");
}

auto config_defaults_produce_a_usable_collector(TestRunner& runner) -> void {
  const auto parsed = dauercollect::app::parse_config({});

  runner.expect(parsed.config.has_value(), "sem argumentos deve ser uma configuracao valida");

  if (!parsed.config.has_value()) {
    return;
  }

  const auto& config = parsed.config.value();

  runner.expect(config.source == dauercollect::app::SourceKind::Simulated,
                "o padrao deve ser a fonte simulada, que roda sem hardware");
  runner.expect(config.broker_port == 1883, "a porta padrao deve ser a do MQTT");
  runner.expect(config.sync_on_write, "a durabilidade deve vir ligada por padrao");
}

auto config_reads_every_option(TestRunner& runner) -> void {
  const std::vector<std::string_view> arguments{"--source",
                                                "socketcan",
                                                "--can-interface",
                                                "can1",
                                                "--fleet",
                                                "fazenda-sul",
                                                "--equipment",
                                                "trator-07",
                                                "--journal",
                                                "/tmp/x.journal",
                                                "--broker-host",
                                                "broker.local",
                                                "--broker-port",
                                                "8883",
                                                "--client-id",
                                                "coletor-7",
                                                "--username",
                                                "u",
                                                "--password",
                                                "p",
                                                "--cycle-interval-ms",
                                                "50",
                                                "--max-readings",
                                                "16",
                                                "--max-cycles",
                                                "3",
                                                "--no-sync",
                                                "--debug"};

  const auto parsed = dauercollect::app::parse_config(arguments);

  runner.expect(parsed.config.has_value(), "a linha de comando completa deve ser aceita");

  if (!parsed.config.has_value()) {
    return;
  }

  const auto& config = parsed.config.value();

  runner.expect(config.source == dauercollect::app::SourceKind::SocketCan, "fonte deve ser lida");
  runner.expect(config.can_interface == "can1", "interface CAN deve ser lida");
  runner.expect(config.fleet == "fazenda-sul" && config.equipment == "trator-07",
                "identidade deve ser lida");
  runner.expect(config.journal_path == "/tmp/x.journal", "caminho do journal deve ser lido");
  runner.expect(config.broker_host == "broker.local" && config.broker_port == 8883,
                "endereco do broker deve ser lido");
  runner.expect(config.client_id == "coletor-7" && config.username == "u" && config.password == "p",
                "credenciais devem ser lidas");
  runner.expect(config.cycle_interval == std::chrono::milliseconds{50}, "ritmo deve ser lido");
  runner.expect(config.max_readings_per_cycle == 16 && config.max_cycles == 3,
                "tetos devem ser lidos");
  runner.expect(!config.sync_on_write && config.debug, "flags sem valor devem ser lidas");
}

auto config_refuses_what_it_cannot_honour(TestRunner& runner) -> void {
  using dauercollect::app::parse_config;

  const std::vector<std::vector<std::string_view>> invalid{
      {"--opcao-que-nao-existe"},        {"--broker-port"},          {"--broker-port", "70000"},
      {"--broker-port", "nao-e-numero"}, {"--source", "carro-pipa"}, {"--max-readings", "0"},
      {"--cycle-interval-ms", "-1"},
  };

  for (const auto& arguments : invalid) {
    const auto parsed = parse_config(arguments);

    runner.expect(!parsed.config.has_value() && !parsed.message.empty(),
                  "argumento invalido deve virar erro com mensagem, nao valor silencioso");
  }

  const auto help = parse_config(std::vector<std::string_view>{"--help"});
  runner.expect(help.help_requested && !help.config.has_value(),
                "--help deve pedir ajuda em vez de rodar o coletor");
}

auto config_names_the_right_problem(TestRunner& runner) -> void {
  using dauercollect::app::parse_config;

  // As duas falhas se parecem na linha de comando e nao se parecem em nada para quem le a
  // mensagem. Trocar uma pela outra manda quem digitou errado procurar um valor ausente
  // em vez do proprio nome da opcao -- e e o que acontece se a checagem de "falta valor"
  // vier antes de saber se a opcao existe.
  const auto typo = parse_config(std::vector<std::string_view>{"--flet"});
  runner.expect(typo.message.contains("desconhecida"),
                "opcao inexistente no fim da linha deve ser reportada como desconhecida");

  const auto missing = parse_config(std::vector<std::string_view>{"--fleet"});
  runner.expect(missing.message.contains("exige um valor"),
                "opcao valida sem valor deve ser reportada como valor faltando");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("ciclo leva a leitura da fonte ao broker", cycle_moves_readings_from_source_to_broker);
  runner.run("nada e confirmado antes do broker confirmar",
             nothing_is_acknowledged_before_the_broker_confirms);
  runner.run("falha de publicacao interrompe o ciclo",
             a_failed_publish_stops_the_cycle_instead_of_skipping_ahead);
  runner.run("backlog escoa em ordem quando a rede volta",
             the_backlog_drains_in_order_when_the_broker_returns);
  runner.run("teto por ciclo e respeitado", the_per_cycle_ceiling_is_respected);
  runner.run("configuracao padrao ja e utilizavel", config_defaults_produce_a_usable_collector);
  runner.run("configuracao le todas as opcoes", config_reads_every_option);
  runner.run("configuracao recusa o que nao consegue honrar", config_refuses_what_it_cannot_honour);
  runner.run("configuracao nomeia o problema certo", config_names_the_right_problem);

  return runner.report();
}
