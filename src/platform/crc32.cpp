#include "dauercollect/platform/crc32.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace dauercollect::platform {
namespace {

constexpr std::uint32_t reflected_polynomial = 0xEDB88320U;
constexpr std::size_t table_size = 256;

/// Tabela por byte, construida em tempo de compilacao.
///
/// `consteval` em vez de tabela literal colada no arquivo: o polinomio fica visivel e
/// conferivel, e nao ha 256 constantes magicas que ninguem consegue revisar.
consteval auto build_table() -> std::array<std::uint32_t, table_size> {
  std::array<std::uint32_t, table_size> table{};

  for (std::size_t index = 0; index < table_size; ++index) {
    auto remainder = static_cast<std::uint32_t>(index);

    for (int bit = 0; bit < 8; ++bit) {
      const bool is_set = (remainder & 1U) != 0U;
      remainder >>= 1U;

      if (is_set) {
        remainder ^= reflected_polynomial;
      }
    }

    // Indice limitado pelo proprio laco, e a funcao e `consteval`: qualquer acesso fora
    // do vetor seria erro de compilacao, nao comportamento indefinido em execucao.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
    table[index] = remainder;
  }

  return table;
}

constexpr auto crc_table = build_table();

} // namespace

auto crc32(std::string_view data) noexcept -> std::uint32_t {
  std::uint32_t remainder = 0xFFFFFFFFU;

  for (const char character : data) {
    const auto byte = static_cast<std::uint8_t>(character);
    const auto index = static_cast<std::uint8_t>(remainder ^ byte);

    // `index` e um `std::uint8_t` e a tabela tem 256 entradas: o tipo ja garante o
    // limite, e `at()` cobraria uma verificacao por byte processado para reprovar uma
    // condicao impossivel.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
    remainder = crc_table[index] ^ (remainder >> 8U);
  }

  return remainder ^ 0xFFFFFFFFU;
}

} // namespace dauercollect::platform
