#pragma once

#include <string>

namespace dauercollect::domain {

/// Identidade de um equipamento dentro de uma frota (fazenda/frota + equipamento).
///
/// Responsabilidade: garantir uma identidade valida para compor topico de uplink.
/// Invariantes, validados na construcao: `fleet` e `id` nao sao vazios nem em branco, e
/// nenhum contem o separador de topico `/`. Construir com dado invalido lanca
/// `std::invalid_argument` (erro de dado externo, nao de programacao).
class Equipment final {
public:
  /// Lanca `std::invalid_argument` se `fleet`/`id` for em branco ou contiver `/`.
  Equipment(std::string fleet, std::string id);

  [[nodiscard]] auto fleet() const noexcept -> const std::string&;
  [[nodiscard]] auto id() const noexcept -> const std::string&;

  /// Segmento de topico `fleet/id`, seguro por construcao (partes nao contem `/`).
  [[nodiscard]] auto topic_name() const -> std::string;

private:
  std::string fleet_;
  std::string id_;
};

/// Igualdade por valor: mesma frota e mesmo id.
[[nodiscard]] auto operator==(const Equipment& lhs, const Equipment& rhs) noexcept -> bool;

} // namespace dauercollect::domain
