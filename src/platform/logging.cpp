#include "dauercollect/platform/logging.hpp"

#include <iostream>
#include <string_view>

namespace dauercollect::platform {
namespace {

/// Estado de depuracao atras de um acessor, em vez de variavel de namespace.
///
/// Um estatico global mutavel e inicializado antes de `main` e visivel a todo o arquivo;
/// o estatico local nasce na primeira chamada e so pode ser tocado por estas duas
/// funcoes, que e exatamente o alcance que este estado precisa ter.
[[nodiscard]] auto debug_flag() noexcept -> bool& {
  static bool enabled = false;
  return enabled;
}

} // namespace

auto log(LogLevel level, std::string_view message) -> void {
  // Uma unica insercao no stream, e nao um encadeamento de `<<`: com varias threads, o
  // encadeamento intercala pedacos de linhas diferentes e o log fica ilegivel justamente
  // quando ha mais coisa acontecendo.
  std::clog << ('<' + std::to_string(static_cast<int>(level)) + '>' + std::string{message} + '\n');
}

auto log_error(std::string_view message) -> void {
  log(LogLevel::Error, message);
}

auto log_warning(std::string_view message) -> void {
  log(LogLevel::Warning, message);
}

auto log_info(std::string_view message) -> void {
  log(LogLevel::Info, message);
}

auto set_debug_enabled(bool enabled) noexcept -> void {
  debug_flag() = enabled;
}

auto log_debug(std::string_view message) -> void {
  if (debug_flag()) {
    log(LogLevel::Debug, message);
  }
}

} // namespace dauercollect::platform
