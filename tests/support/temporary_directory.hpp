#pragma once

#include <filesystem>
#include <random>
#include <string>
#include <system_error>

namespace dauercollect::testing {

/// Diretorio temporario proprio de um caso de teste, apagado no destrutor.
///
/// Cada instancia usa um nome aleatorio em vez de um fixo: casos que compartilhassem
/// caminho passariam sozinhos e falhariam quando rodados juntos, que e o tipo de falha
/// que se costuma culpar no "teste instavel" em vez de no teste errado.
class TemporaryDirectory final {
public:
  TemporaryDirectory() {
    std::random_device entropy;
    auto candidate =
        std::filesystem::temp_directory_path() / ("dauercollect-test-" + std::to_string(entropy()));

    while (std::filesystem::exists(candidate)) {
      candidate = std::filesystem::temp_directory_path() /
                  ("dauercollect-test-" + std::to_string(entropy()));
    }

    std::filesystem::create_directories(candidate);
    path_ = candidate;
  }

  TemporaryDirectory(const TemporaryDirectory&) = delete;
  TemporaryDirectory(TemporaryDirectory&&) = delete;
  auto operator=(const TemporaryDirectory&) -> TemporaryDirectory& = delete;
  auto operator=(TemporaryDirectory&&) -> TemporaryDirectory& = delete;

  ~TemporaryDirectory() {
    // Destrutor nao pode lancar; a sobrecarga com `error_code` e a unica forma correta de
    // remover aqui. Falhar a limpeza deixa lixo em /tmp, o que e preferivel a derrubar o
    // processo de teste e perder o relatorio.
    std::error_code error;
    std::filesystem::remove_all(path_, error);
  }

  [[nodiscard]] auto path() const -> const std::filesystem::path& { return path_; }

  [[nodiscard]] auto file(const std::string& name) const -> std::filesystem::path {
    return path_ / name;
  }

private:
  std::filesystem::path path_;
};

} // namespace dauercollect::testing
