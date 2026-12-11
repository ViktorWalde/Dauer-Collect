// Alvo: leitura da linha de comando (`parse_config`).
//
// A entrada e dividida em argumentos no byte nulo, como o kernel entrega `argv`.
// Propriedades:
//   1. nunca lanca: argumento errado e uso incorreto, e o contrato devolve erro;
//   2. erro sempre tem mensagem; sucesso nunca tem configuracao parcial;
//   3. o que foi aceito respeita os limites que o resto do programa assume.

#include "dauercollect/app/config.hpp"
#include "support/fuzz_input.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;

// NOLINTNEXTLINE(readability-identifier-naming): nome fixado pela interface do libFuzzer.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  const auto text = FuzzInput::as_string(std::span{data, size});

  std::vector<std::string_view> arguments;
  std::size_t start = 0;

  while (start <= text.size()) {
    const auto end = text.find('\0', start);
    const auto stop = end == std::string::npos ? text.size() : end;
    arguments.push_back(std::string_view{text}.substr(start, stop - start));
    start = stop + 1;
  }

  try {
    const auto result = dauercollect::app::parse_config(arguments);

    if (result.help_requested) {
      require(!result.config.has_value(), "--help nao devolve configuracao");
      return 0;
    }

    if (!result.config.has_value()) {
      require(!result.message.empty(), "erro de configuracao precisa dizer o que esta errado");
      return 0;
    }

    require(result.config->max_readings_per_cycle > 0, "ciclo com zero leituras nao escoa a fila");
  } catch (const std::exception& error) {
    require(false, std::string{"parse_config nao pode lancar: "} + error.what());
  }

  return 0;
}
