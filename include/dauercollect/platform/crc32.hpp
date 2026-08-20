#pragma once

#include <cstdint>
#include <string_view>

namespace dauercollect::platform {

/// CRC-32 (IEEE 802.3, refletido, polinomio 0xEDB88320) sobre bytes arbitrarios.
///
/// Usado pela fila duravel para separar "linha que o processo escreveu" de "linha que o
/// disco devolveu diferente do que foi escrito". Nao e hash criptografico e nao pretende
/// resistir a adulteracao deliberada; resolve o caso real em campo, que e cartao SD ou
/// eMMC devolvendo setor parcialmente gravado apos queda de energia.
[[nodiscard]] auto crc32(std::string_view data) noexcept -> std::uint32_t;

} // namespace dauercollect::platform
