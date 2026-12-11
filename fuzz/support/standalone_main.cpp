// Executor deterministico do corpus, usado quando o alvo nao e linkado com o libFuzzer.
//
// Com gcc, sob Valgrind ou no preset `debug`, o mesmo `LLVMFuzzerTestOneInput` roda uma vez
// sobre cada arquivo do corpus versionado, em ordem lexicografica. E o que torna todo achado
// antigo do fuzzer um teste de regressao comum, que roda em qualquer compilador e nao
// depende de tempo, semente nem sorte.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// NOLINTNEXTLINE(readability-identifier-naming): nome fixado pela interface do libFuzzer.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int;

namespace {

[[nodiscard]] auto read_file(const std::filesystem::path& path) -> std::string {
  // Por tamanho, e nao por `istreambuf_iterator`: em -O2/-O3 o GCC 14 inlina o iterador ate
  // dentro da libstdc++ e dispara `-Wnull-dereference` la (ver tests/queue_tests.cpp).
  std::ifstream input{path, std::ios::binary | std::ios::ate};
  if (!input) {
    std::cerr << "entrada de corpus ilegivel: " << path << '\n';
    std::exit(EXIT_FAILURE);
  }
  std::string content(static_cast<std::size_t>(input.tellg()), '\0');
  input.seekg(0);
  input.read(content.data(), static_cast<std::streamsize>(content.size()));
  if (!input) {
    std::cerr << "entrada de corpus ilegivel: " << path << '\n';
    std::exit(EXIT_FAILURE);
  }
  return content;
}

/// Arquivos a executar, ja em ordem estavel: diretorio vira a lista dos seus arquivos.
[[nodiscard]] auto collect_inputs(std::span<char*> arguments)
    -> std::vector<std::filesystem::path> {
  std::vector<std::filesystem::path> inputs;

  for (const char* argument : arguments) {
    const std::filesystem::path path{argument};

    // Caminho que nao existe reprova, em vez de virar uma entrada vazia: um diretorio de
    // corpus com o nome errado no CMake passaria executando so a entrada vazia.
    if (!std::filesystem::exists(path)) {
      std::cerr << "entrada de corpus inexistente: " << path << '\n';
      std::exit(EXIT_FAILURE);
    }
    if (std::filesystem::is_directory(path)) {
      for (const auto& entry : std::filesystem::directory_iterator{path}) {
        if (entry.is_regular_file()) {
          inputs.push_back(entry.path());
        }
      }
    } else {
      inputs.push_back(path);
    }
  }

  // `directory_iterator` nao promete ordem. Sem ordenar, duas maquinas executariam o
  // corpus em sequencias diferentes, e um defeito dependente de estado acumulado
  // apareceria numa e nao na outra.
  std::ranges::sort(inputs);
  return inputs;
}

} // namespace

auto main(int argc, char** argv) -> int {
  const std::span arguments{argv, static_cast<std::size_t>(argc)};
  const auto inputs = collect_inputs(arguments.subspan(1));

  // Corpus vazio reprovado, e nao aprovado: um caminho errado no CMake transformaria a
  // regressao inteira em um teste que passa sem executar nada.
  if (inputs.empty()) {
    std::cerr << "nenhuma entrada de corpus encontrada\n";
    return EXIT_FAILURE;
  }

  for (const auto& input : inputs) {
    const auto bytes = read_file(input);
    // Copia com folga zero em heap: um alvo que leia um byte alem do fim cai no ASan, e
    // nao em memoria vizinha valida que esconderia o erro.
    const std::vector<std::uint8_t> exact{bytes.begin(), bytes.end()};
    static_cast<void>(LLVMFuzzerTestOneInput(exact.data(), exact.size()));
  }

  std::cout << "ok: " << inputs.size() << " entradas do corpus\n";
  return EXIT_SUCCESS;
}
