#pragma once

#include <cstddef>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace dauercollect::testing {

/// Harness de teste minimo, sem dependencia externa, usado pelos alvos de CTest.
///
/// Tres decisoes deliberadas:
/// - nenhuma falha interrompe a execucao: todos os casos rodam e o relatorio final lista
///   tudo de uma vez, em vez de revelar um problema por compilacao;
/// - o processo termina por `return` do `main`, nunca por `std::exit`, para que
///   destrutores rodem e o preset com sanitizers analise um encerramento normal;
/// - toda falha carrega arquivo e linha via `std::source_location`, entao a mensagem
///   descreve a regra violada e nao precisa repetir onde ela mora.
class TestRunner final {
public:
  /// Executa um caso nomeado, passando o proprio runner ao corpo.
  ///
  /// Excecao que escape do corpo vira falha deste caso, nunca aborto do processo: um
  /// teste quebrado nao pode esconder o resultado dos demais.
  template <typename Callable>
  auto run(std::string_view name, Callable&& body,
           std::source_location where = std::source_location::current()) -> void {
    current_case_ = name;
    ++cases_;

    try {
      std::forward<Callable>(body)(*this);
    } catch (const std::exception& error) {
      fail(std::string{"excecao inesperada: "} + error.what(), where);
    } catch (...) {
      fail("excecao inesperada de tipo desconhecido", where);
    }

    current_case_ = {};
  }

  /// Verifica uma condicao. `message` descreve a regra que deveria valer.
  auto expect(bool condition, std::string_view message,
              std::source_location where = std::source_location::current()) -> void {
    ++checks_;

    if (!condition) {
      fail(std::string{message}, where);
    }
  }

  /// Verifica que `body` lanca `Exception`. Falha se nao lancar nada ou lancar outro tipo.
  ///
  /// Distinguir os dois casos importa: "nao validou" e "validou e lancou o tipo errado"
  /// tem causas diferentes, e um try/catch com booleano na mao confunde os dois.
  template <typename Exception, typename Callable>
  auto expect_throws(Callable&& body, std::string_view message,
                     std::source_location where = std::source_location::current()) -> void {
    ++checks_;

    try {
      std::forward<Callable>(body)();
    } catch (const Exception&) {
      return;
    } catch (...) {
      fail(std::string{message} + " (lancou excecao de outro tipo)", where);
      return;
    }

    fail(std::string{message} + " (nao lancou excecao)", where);
  }

  /// Resumo final e codigo de saida para o `main`.
  [[nodiscard]] auto report() const -> int {
    if (failures_ == 0) {
      std::cout << "ok: " << cases_ << " casos, " << checks_ << " verificacoes\n";
      return EXIT_SUCCESS;
    }

    std::cerr << "FALHOU: " << failures_ << " verificacao(oes) de " << checks_ << " em " << cases_
              << " casos\n";
    return EXIT_FAILURE;
  }

private:
  auto fail(const std::string& message, const std::source_location& where) -> void {
    ++failures_;

    std::cerr << "caso: " << current_case_ << '\n'
              << "  falha: " << message << '\n'
              << "  em:    " << where.file_name() << ':' << where.line() << '\n';
  }

  std::string_view current_case_;
  std::size_t cases_{0};
  std::size_t checks_{0};
  std::size_t failures_{0};
};

} // namespace dauercollect::testing
