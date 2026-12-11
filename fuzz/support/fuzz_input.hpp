#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>

namespace dauercollect::fuzzing {

/// Propriedade violada: descreve, aponta o lugar e aborta.
///
/// `abort`, e nao excecao: o libFuzzer trata `SIGABRT` como achado e grava a entrada que o
/// provocou, e o executor de regressao (standalone_main.cpp) transforma o mesmo sinal em
/// teste reprovado. Uma excecao poderia ser engolida por um `catch` do proprio codigo sob
/// teste e esconder exatamente o defeito que o alvo existe para encontrar.
[[noreturn]] inline auto violated(std::string_view property, std::source_location where) -> void {
  std::cerr << "propriedade violada: " << property << '\n'
            << "  em: " << where.file_name() << ':' << where.line() << '\n';
  std::abort();
}

inline auto require(bool condition, std::string_view property,
                    std::source_location where = std::source_location::current()) -> void {
  if (!condition) {
    violated(property, where);
  }
}

/// `require(opcional.has_value())` seguido do valor, num passo so. Com o `[[noreturn]]` de
/// `violated` a analise de fluxo do clang-tidy enxerga que o acesso so acontece com valor;
/// atraves de `require` ela nao enxerga, e cada uso viraria um NOLINT.
template <typename T>
[[nodiscard]] auto require_value(const std::optional<T>& value, std::string_view property,
                                 std::source_location where = std::source_location::current())
    -> const T& {
  if (!value.has_value()) {
    violated(property, where);
  }
  return *value;
}

/// Opcional temporario devolveria referencia pendurada: quem chama guarda o opcional antes.
template <typename T>
auto require_value(const std::optional<T>&& value, std::string_view property,
                   std::source_location where = std::source_location::current())
    -> const T& = delete;

/// Consome bytes de entrada do fuzzer como valores estruturados.
///
/// Equivalente minimo ao `FuzzedDataProvider` do LLVM, escrito aqui porque aquele header so
/// existe com clang: os alvos tambem compilam com gcc, para que a regressao sobre o corpus
/// rode em todo preset, inclusive sob Valgrind. Entrada esgotada nunca e erro: cada leitura
/// devolve zero ou vazio, e o alvo continua deterministico para qualquer tamanho.
class FuzzInput final {
public:
  explicit FuzzInput(std::span<const std::uint8_t> bytes) noexcept : bytes_{bytes} {}

  [[nodiscard]] auto empty() const noexcept -> bool { return position_ >= bytes_.size(); }

  [[nodiscard]] auto remaining() const noexcept -> std::size_t {
    return empty() ? 0 : bytes_.size() - position_;
  }

  /// Inteiro montado em little-endian com ate `sizeof(Integer)` bytes da entrada.
  template <std::unsigned_integral Integer> [[nodiscard]] auto take_integral() noexcept -> Integer {
    Integer value{0};

    for (std::size_t index = 0; index < sizeof(Integer) && !empty(); ++index) {
      value =
          static_cast<Integer>(value | (static_cast<Integer>(bytes_[position_]) << (8U * index)));
      ++position_;
    }

    return value;
  }

  [[nodiscard]] auto take_bool() noexcept -> bool {
    return (take_integral<std::uint8_t>() & 1U) != 0U;
  }

  /// Ate `count` bytes, sem copiar.
  [[nodiscard]] auto take_bytes(std::size_t count) noexcept -> std::span<const std::uint8_t> {
    const auto taken = std::min(count, remaining());
    const auto view = bytes_.subspan(position_, taken);
    position_ += taken;
    return view;
  }

  /// Texto com tamanho prefixado por um byte, limitado a `max_length`.
  [[nodiscard]] auto take_short_string(std::size_t max_length) -> std::string {
    const auto length = std::min<std::size_t>(take_integral<std::uint8_t>(), max_length);
    return as_string(take_bytes(length));
  }

  /// Todo o resto da entrada, como texto.
  [[nodiscard]] auto take_remaining_string() -> std::string {
    return as_string(take_bytes(remaining()));
  }

  [[nodiscard]] static auto as_string(std::span<const std::uint8_t> bytes) -> std::string {
    std::string text;
    text.reserve(bytes.size());

    for (const auto byte : bytes) {
      text.push_back(static_cast<char>(byte));
    }

    return text;
  }

private:
  std::span<const std::uint8_t> bytes_;
  std::size_t position_{0};
};

} // namespace dauercollect::fuzzing
