#pragma once

#include <cstdint>

namespace dauercollect::domain {

/// Identidade forte de um parametro J1939 (SPN - Suspect Parameter Number).
///
/// Responsabilidade: distinguir "numero do parametro" de um inteiro qualquer, para que o
/// compilador impeca trocar um SPN por um valor bruto ou por outra contagem. Nao
/// interpreta nem escala o parametro; apenas o identifica.
class Spn final {
public:
  using Value = std::uint32_t;

  explicit constexpr Spn(Value value) noexcept : value_{value} {}

  /// Numero do SPN, sem transformacao.
  [[nodiscard]] constexpr auto value() const noexcept -> Value { return value_; }

private:
  Value value_;
};

/// Igualdade por valor: dois SPN sao iguais quando identificam o mesmo parametro.
[[nodiscard]] constexpr auto operator==(Spn lhs, Spn rhs) noexcept -> bool {
  return lhs.value() == rhs.value();
}

} // namespace dauercollect::domain
