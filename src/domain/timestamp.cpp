#include "dauercollect/domain/timestamp.hpp"

#include <chrono>
#include <cstddef>
#include <format>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace dauercollect::domain {
namespace {

/// Tamanho de `YYYY-MM-DDThh:mm:ss.mmmZ`, o unico formato aceito no contrato.
constexpr std::size_t iso8601_length = 24;

} // namespace

auto format_iso8601_utc(Timestamp timestamp) -> std::string {
  // floor, e nao round nem cast: truncar para baixo garante que o instante formatado
  // jamais seja posterior ao instante da aquisicao, inclusive antes da epoch, onde a
  // divisao inteira arredondaria na direcao errada (para o futuro).
  const auto truncated = std::chrono::floor<std::chrono::milliseconds>(timestamp);

  // O tipo carrega a precisao: formatar um `sys_time<milliseconds>` com %T produz
  // exatamente tres digitos de fracao, com zero a esquerda, sem montar a string na mao.
  // `sys_time` e sempre UTC por definicao, entao o fuso da maquina nao participa.
  return std::format("{:%FT%TZ}", truncated);
}

auto parse_iso8601_utc(std::string_view text) -> std::optional<Timestamp> {
  // Checar tamanho e sufixo antes de parsear descarta de imediato o que tem fuso
  // diferente (`+03:00`), precisao diferente ou lixo no fim. `from_stream` sozinho
  // aceitaria um prefixo valido e ignoraria o resto, transformando registro corrompido
  // em leitura silenciosamente errada.
  if (text.size() != iso8601_length || !text.ends_with('Z')) {
    return std::nullopt;
  }

  std::istringstream input{std::string{text}};
  std::chrono::sys_time<std::chrono::milliseconds> parsed{};
  input >> std::chrono::parse("%FT%TZ", parsed);

  if (input.fail()) {
    return std::nullopt;
  }

  return Timestamp{parsed};
}

} // namespace dauercollect::domain
