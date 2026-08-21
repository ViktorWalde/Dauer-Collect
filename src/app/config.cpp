#include "dauercollect/app/config.hpp"

#include "dauercollect/platform/number_scanning.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace dauercollect::app {
namespace {

using platform::parse_exact;

[[nodiscard]] auto make_error(std::string message) -> ConfigResult {
  return ConfigResult{
      .config = std::nullopt, .message = std::move(message), .help_requested = false};
}

/// Opcoes que exigem um valor depois do nome.
///
/// Existe para separar duas falhas que se parecem na linha de comando e nao se parecem em
/// nada para quem le a mensagem: `--fleet` no fim da linha e uma opcao valida sem o valor
/// dela, e `--flet` no fim da linha e um erro de digitacao. Sem esta lista, a checagem de
/// "falta valor" vem primeiro e responde as duas do mesmo jeito, mandando quem digitou
/// errado procurar um valor ausente em vez do proprio nome.
///
/// A lista acompanha a cadeia de comparacoes abaixo. Se as duas divergirem, a opcao
/// esquecida aqui e recusada como desconhecida -- ruido visivel, e nao valor lido do
/// lugar errado.
[[nodiscard]] auto takes_value(std::string_view argument) noexcept -> bool {
  constexpr std::array<std::string_view, 13> options_with_value{
      "--source",
      "--can-interface",
      "--fleet",
      "--equipment",
      "--journal",
      "--broker-host",
      "--broker-port",
      "--client-id",
      "--username",
      "--password",
      "--max-readings",
      "--max-cycles",
      "--cycle-interval-ms",
  };

  return std::ranges::find(options_with_value, argument) != options_with_value.end();
}

} // namespace

auto usage_text() -> std::string {
  return R"(dauercollect - coletor de telemetria CAN/J1939 com fila duravel

Uso: dauercollect_app [opcoes]

Fonte de leituras:
  --source <simulated|socketcan>  origem dos quadros            (padrao: simulated)
  --can-interface <nome>          interface SocketCAN           (padrao: vcan0)

Identidade:
  --fleet <nome>                  frota/fazenda                 (padrao: fazenda-norte)
  --equipment <nome>              equipamento                   (padrao: colheitadeira-01)

Fila duravel:
  --journal <caminho>             arquivo da fila               (padrao: dauercollect.journal)
  --no-sync                       nao chamar fsync a cada registro (so em bancada)

Uplink MQTT:
  --broker-host <host>            endereco do broker            (padrao: 127.0.0.1)
  --broker-port <porta>           porta do broker               (padrao: 1883)
  --client-id <id>                identificador MQTT            (padrao: dauercollect)
  --username <usuario>            usuario MQTT                  (padrao: vazio)
  --password <senha>              senha MQTT                    (padrao: vazio)

Ritmo:
  --cycle-interval-ms <ms>        pausa entre ciclos ociosos    (padrao: 200)
  --max-readings <n>              teto de leituras por ciclo    (padrao: 256)
  --max-cycles <n>                encerra apos n ciclos; 0 = sem limite

Diagnostico:
  --debug                         liga o log de depuracao
  --help                          mostra esta ajuda
)";
}

auto parse_config(std::span<const std::string_view> arguments) -> ConfigResult {
  Config config;

  for (std::size_t index = 0; index < arguments.size(); ++index) {
    const std::string_view argument = arguments[index];

    if (argument == "--help" || argument == "-h") {
      return ConfigResult{.config = std::nullopt, .message = usage_text(), .help_requested = true};
    }

    if (argument == "--debug") {
      config.debug = true;
      continue;
    }

    if (argument == "--no-sync") {
      config.sync_on_write = false;
      continue;
    }

    // Nome antes de valor: so faz sentido cobrar o valor de uma opcao que existe.
    if (!takes_value(argument)) {
      return make_error(std::format("opcao desconhecida: '{}'", argument));
    }

    // Toda opcao daqui para baixo tem valor. Checar a existencia do proximo argumento
    // uma vez so evita repetir o mesmo `if` em cada ramo -- e evita o erro classico de
    // esquecer a checagem em um deles e ler fora do vetor.
    if (index + 1 >= arguments.size()) {
      return make_error(std::format("opcao '{}' exige um valor", argument));
    }

    const std::string_view value = arguments[++index];

    if (argument == "--source") {
      if (value == "simulated") {
        config.source = SourceKind::Simulated;
      } else if (value == "socketcan") {
        config.source = SourceKind::SocketCan;
      } else {
        return make_error(std::format("fonte desconhecida: '{}'", value));
      }

      continue;
    }

    if (argument == "--can-interface") {
      config.can_interface = value;
    } else if (argument == "--fleet") {
      config.fleet = value;
    } else if (argument == "--equipment") {
      config.equipment = value;
    } else if (argument == "--journal") {
      config.journal_path = value;
    } else if (argument == "--broker-host") {
      config.broker_host = value;
    } else if (argument == "--client-id") {
      config.client_id = value;
    } else if (argument == "--username") {
      config.username = value;
    } else if (argument == "--password") {
      config.password = value;
    } else if (argument == "--broker-port") {
      if (!parse_exact(value, config.broker_port)) {
        return make_error(std::format("porta invalida: '{}'", value));
      }
    } else if (argument == "--max-readings") {
      if (!parse_exact(value, config.max_readings_per_cycle) ||
          config.max_readings_per_cycle == 0) {
        return make_error(
            std::format("--max-readings exige um inteiro positivo, veio '{}'", value));
      }
    } else if (argument == "--max-cycles") {
      if (!parse_exact(value, config.max_cycles)) {
        return make_error(std::format("--max-cycles exige um inteiro, veio '{}'", value));
      }
    } else if (argument == "--cycle-interval-ms") {
      std::uint32_t milliseconds = 0;

      if (!parse_exact(value, milliseconds)) {
        return make_error(std::format("--cycle-interval-ms exige um inteiro, veio '{}'", value));
      }

      config.cycle_interval = std::chrono::milliseconds{milliseconds};
    } else {
      return make_error(std::format("opcao desconhecida: '{}'", argument));
    }
  }

  return ConfigResult{.config = config, .message = {}, .help_requested = false};
}

} // namespace dauercollect::app
