#pragma once

#include <string>

namespace dauercollect::domain {

/// Identidade de um equipamento dentro de uma frota (fazenda/frota + equipamento).
///
/// Responsabilidade: garantir uma identidade valida para compor topico de uplink.
/// Invariantes, validados na construcao: `fleet` e `id` nao sao vazios e usam apenas
/// letras ASCII, digitos, `-`, `_` e `.`. Construir com dado invalido lanca
/// `std::invalid_argument` (erro de dado externo, nao de programacao).
///
/// A restricao de alfabeto nao e purismo: a identidade vira segmento de topico MQTT e
/// valor dentro de um registro JSON. `/` quebraria a hierarquia do topico, `+` e `#`
/// transformariam a publicacao em curinga de assinatura, e aspas, barra invertida ou
/// caractere de controle exigiriam escape em toda camada que tocasse o nome. Restringir
/// na fronteira do dominio resolve os tres problemas em um lugar so.
class Equipment final {
public:
  /// Lanca `std::invalid_argument` se `fleet`/`id` for vazio ou tiver caractere proibido.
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

/// Ordem lexicografica por `fleet`, depois por `id`.
///
/// Existe para usar `Equipment` como chave de mapa ordenado (contagem de sequencia por
/// equipamento), sem obrigar cada chamador a inventar a propria chave de string.
[[nodiscard]] auto operator<(const Equipment& lhs, const Equipment& rhs) noexcept -> bool;

} // namespace dauercollect::domain
