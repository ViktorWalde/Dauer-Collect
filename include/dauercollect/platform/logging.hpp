#pragma once

#include <cstdint>
#include <string_view>

namespace dauercollect::platform {

/// Severidade, nos nomes que o systemd-journald entende.
enum class LogLevel : std::uint8_t {
  Error = 3,
  Warning = 4,
  Info = 6,
  Debug = 7,
};

/// Escreve uma linha de log em stderr, no formato que o journald sabe classificar.
///
/// Duas decisoes:
///
/// - **stderr, nao arquivo.** Sob systemd, stderr ja vai para o journal, com rotacao,
///   carimbo de tempo e limite de tamanho resolvidos. Um arquivo proprio recriaria tudo
///   isso pior, e em um equipamento sem disco sobrando seria o proximo problema.
/// - **Prefixo `<N>`.** E a convencao que o journald usa para extrair a prioridade da
///   linha, entao `journalctl -p err` passa a funcionar sem nenhuma biblioteca de log.
///   Fora do systemd, o prefixo e apenas um par de caracteres a mais na frente da linha.
auto log(LogLevel level, std::string_view message) -> void;

auto log_error(std::string_view message) -> void;
auto log_warning(std::string_view message) -> void;
auto log_info(std::string_view message) -> void;

/// Liga as mensagens de depuracao, desligadas por padrao.
auto set_debug_enabled(bool enabled) noexcept -> void;
auto log_debug(std::string_view message) -> void;

} // namespace dauercollect::platform
