#include "dauercollect/platform/number_scanning.hpp"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <system_error>

namespace dauercollect::platform {

auto scan_unsigned(std::string_view text, int base) noexcept -> std::optional<ScannedNumber> {
  if (text.empty()) {
    return std::nullopt;
  }

  std::uint64_t value = 0;
  const char* const begin = text.data();
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  const char* const end = begin + text.size();
  const auto [stop, error] = std::from_chars(begin, end, value, base);

  // `stop == begin` cobre o texto que nem comeca com digito; `errc::result_out_of_range`
  // cobre o numero grande demais, que `from_chars` sinaliza em vez de truncar.
  if (error != std::errc{} || stop == begin) {
    return std::nullopt;
  }

  const auto length = static_cast<std::size_t>(stop - begin);

  // Zero a esquerda: `0` sozinho vale, `007` nao. Sem esta recusa, o mesmo registro teria
  // varias grafias validas e a comparacao byte a byte do journal deixaria de significar
  // alguma coisa.
  if (length > 1 && text.front() == '0') {
    return std::nullopt;
  }

  return ScannedNumber{.value = value, .length = length};
}

auto parse_fixed_hex(std::string_view text, std::uint32_t& target) noexcept -> bool {
  constexpr std::size_t max_digits = 8; // 32 bits

  if (text.empty() || text.size() > max_digits) {
    return false;
  }

  std::uint32_t value = 0;

  for (const char character : text) {
    // Tabela de digitos escrita a mao em vez de `std::isxdigit`: as funcoes de `<cctype>`
    // dependem da locale ativa e recebem `int`, o que as torna uma fonte classica de
    // comportamento indefinido com `char` de valor negativo.
    std::uint32_t digit = 0;

    if (character >= '0' && character <= '9') {
      digit = static_cast<std::uint32_t>(character - '0');
    } else if (character >= 'a' && character <= 'f') {
      digit = static_cast<std::uint32_t>(character - 'a') + 10U;
    } else if (character >= 'A' && character <= 'F') {
      digit = static_cast<std::uint32_t>(character - 'A') + 10U;
    } else {
      return false;
    }

    value = (value << 4U) | digit;
  }

  target = value;
  return true;
}

} // namespace dauercollect::platform
