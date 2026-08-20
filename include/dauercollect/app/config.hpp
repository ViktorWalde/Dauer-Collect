#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace dauercollect::app {

/// De onde as leituras vem.
enum class SourceKind : std::uint8_t {
  /// Quadros J1939 sinteticos, sem barramento. Bancada e demonstracao.
  Simulated,

  /// Barramento CAN real via SocketCAN (`can0` em campo, `vcan0` em bancada).
  SocketCan,
};

/// Configuracao completa do processo, resolvida antes de qualquer recurso ser aberto.
///
/// Tudo tem padrao utilizavel: rodar `dauercollect_app` sem argumento nenhum produz um
/// coletor funcional com fonte simulada. Um binario de campo que exige dez flags para
/// subir e um binario que ninguem consegue diagnosticar as duas da manha.
struct Config final {
  SourceKind source{SourceKind::Simulated};
  std::string can_interface{"vcan0"};

  std::string fleet{"fazenda-norte"};
  std::string equipment{"colheitadeira-01"};

  std::filesystem::path journal_path{"dauercollect.journal"};
  bool sync_on_write{true};

  std::string broker_host{"127.0.0.1"};
  std::uint16_t broker_port{1883};
  std::string client_id{"dauercollect"};
  std::string username;
  std::string password;

  /// Pausa entre ciclos quando nao ha nada a fazer.
  std::chrono::milliseconds cycle_interval{200};

  /// Teto de leituras coletadas e publicadas por ciclo.
  std::size_t max_readings_per_cycle{256};

  /// Encerra apos este numero de ciclos; zero significa rodar ate receber sinal.
  /// Existe para o teste de ponta a ponta terminar sozinho, sem depender de matar o
  /// processo do lado de fora.
  std::size_t max_cycles{0};

  bool debug{false};
};

/// Resultado de interpretar a linha de comando.
struct ConfigResult final {
  /// Preenchido quando os argumentos sao validos e o processo deve rodar.
  std::optional<Config> config;

  /// Texto a imprimir: erro, quando `config` esta vazio; ajuda, quando pedida.
  std::string message;

  /// `--help` foi pedido: imprimir `message` e sair com sucesso, nao com erro.
  bool help_requested{false};
};

/// Interpreta os argumentos (sem o nome do programa).
///
/// Devolve erro em vez de lancar: argumento errado e uso incorreto, e a resposta util e
/// uma mensagem mais o texto de ajuda, nao um `std::terminate` com stack trace.
[[nodiscard]] auto parse_config(std::span<const std::string_view> arguments) -> ConfigResult;

/// Texto de ajuda com todas as opcoes e seus padroes.
[[nodiscard]] auto usage_text() -> std::string;

} // namespace dauercollect::app
