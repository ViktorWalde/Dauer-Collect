#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace dauercollect::platform {

/// Um numero lido do inicio de um texto, e quantos caracteres ele ocupou.
struct ScannedNumber final {
  std::uint64_t value{0};

  /// Caracteres consumidos. Permite ao chamador continuar a partir daqui, sem recontar.
  std::size_t length{0};
};

/// Le um inteiro sem sinal do inicio de `text`, na base indicada.
///
/// Existe para concentrar em um lugar as tres recusas que separam "numero" de "texto que
/// comeca com digito", e que `std::from_chars` sozinho deixa passar:
///
/// - **sem `+` nem `-`**: sinal em campo declarado como sem sinal e dado adulterado;
/// - **sem zero a esquerda**: `007` e `7` deveriam ser o mesmo numero, e aceitar as duas
///   grafias no journal significaria que o mesmo registro tem duas representacoes;
/// - **sem estouro silencioso**: valor acima de 64 bits e recusado, nao truncado.
///
/// Concentra tambem a aritmetica de ponteiro que a interface de `from_chars` exige, para
/// que ela apareca uma vez no projeto em vez de em cada ponto de leitura.
[[nodiscard]] auto scan_unsigned(std::string_view text, int base = 10) noexcept
    -> std::optional<ScannedNumber>;

/// Le um valor hexadecimal de largura fixa, com os zeros a esquerda que ele exige.
///
/// Separado de `scan_unsigned` porque as regras sao opostas: num campo de largura fixa,
/// `0000abcd` e a grafia correta, enquanto num numero decimal de registro `007` e sinal
/// de adulteracao. Um unico leitor com as duas regras teria de escolher uma e errar a
/// outra em silencio.
[[nodiscard]] auto parse_fixed_hex(std::string_view text, std::uint32_t& target) noexcept -> bool;

/// Le um inteiro sem sinal que ocupa `text` inteiro e cabe em `Integer`.
///
/// O limite por tipo nao e detalhe: uma porta de rede lida como `std::uint64_t` e depois
/// truncada para 16 bits transformaria `--broker-port 70000` na porta 4464, sem aviso.
template <typename Integer>
[[nodiscard]] auto parse_exact(std::string_view text, Integer& target) noexcept -> bool {
  const auto scanned = scan_unsigned(text);

  if (!scanned.has_value() || scanned->length != text.size()) {
    return false;
  }

  if (scanned->value > static_cast<std::uint64_t>(std::numeric_limits<Integer>::max())) {
    return false;
  }

  target = static_cast<Integer>(scanned->value);
  return true;
}

} // namespace dauercollect::platform
