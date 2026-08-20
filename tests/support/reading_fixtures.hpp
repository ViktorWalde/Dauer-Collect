#pragma once

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"

#include <chrono>
#include <cstdint>
#include <string>

namespace dauercollect::testing {

/// Instante UTC exato, montado a partir de data e hora do dia.
///
/// Todo teste deste projeto usa instantes fixos, nunca `now()`. Um teste que le o relogio
/// depende de fuso, de horario de verao e do momento em que roda; quando falha na CI as
/// tres da manha, ninguem consegue reproduzir.
[[nodiscard]] inline auto utc_timestamp(std::chrono::year_month_day date,
                                        std::chrono::microseconds time_of_day)
    -> domain::Timestamp {
  return std::chrono::sys_days{date} + time_of_day;
}

/// Instante de referencia usado pelas fixtures: 2026-07-07T12:34:56.789Z.
[[nodiscard]] inline auto reference_timestamp() -> domain::Timestamp {
  return utc_timestamp(std::chrono::year{2026} / 7 / 7,
                       std::chrono::hours{12} + std::chrono::minutes{34} +
                           std::chrono::seconds{56} + std::chrono::milliseconds{789});
}

[[nodiscard]] inline auto sample_equipment(const std::string& id = "colheitadeira-01")
    -> domain::Equipment {
  return domain::Equipment{"fazenda-norte", id};
}

/// Leitura previsivel, com a sequencia como unico eixo que varia.
///
/// A sequencia entra tambem no valor bruto para que duas leituras nunca sejam iguais por
/// acidente: um teste de fila que casasse a leitura errada passaria em silencio se todas
/// as fixtures fossem identicas.
[[nodiscard]] inline auto sample_reading(domain::Reading::Sequence sequence,
                                         const std::string& id = "colheitadeira-01")
    -> domain::Reading {
  return domain::Reading{
      sample_equipment(id),
      domain::Spn{190U},
      1000U + sequence,
      reference_timestamp() + std::chrono::milliseconds{static_cast<std::int64_t>(sequence)},
      sequence,
  };
}

} // namespace dauercollect::testing
