#pragma once

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"

#include <cstdint>
#include <string>

namespace dauercollect::domain {

/// Leitura imutavel de telemetria: uma amostra de um parametro em um instante.
///
/// Responsabilidade: transportar, sem alterar, o que foi adquirido. Uma vez construida
/// nao muda (sem setters). Invariantes de dominio:
/// - `raw_value` e o valor bruto, sem escala nem offset;
/// - `timestamp` e o instante da aquisicao, nunca recalculado depois;
/// - equipamento, SPN e sequencia sao preservados como recebidos.
class Reading final {
public:
  using RawValue = std::uint64_t;
  using Sequence = std::uint64_t;

  Reading(Equipment equipment, Spn spn, RawValue raw_value, Timestamp timestamp, Sequence sequence);

  [[nodiscard]] auto equipment() const noexcept -> const Equipment&;
  [[nodiscard]] auto spn() const noexcept -> Spn;
  [[nodiscard]] auto raw_value() const noexcept -> RawValue;
  [[nodiscard]] auto timestamp() const noexcept -> Timestamp;
  [[nodiscard]] auto sequence() const noexcept -> Sequence;

  /// Topico MQTT de destino desta leitura: `dauer/<fleet>/<id>`.
  [[nodiscard]] auto mqtt_topic() const -> std::string;

private:
  Equipment equipment_;
  Spn spn_;
  RawValue raw_value_;
  Timestamp timestamp_;
  Sequence sequence_;
};

/// Igualdade por valor: mesma aquisicao em todos os campos.
///
/// A fila usa esta igualdade para casar o `ack` com a leitura publicada. Comparar todos
/// os campos, e nao so `(equipamento, sequencia)`, mantem a fila honesta: se um dia duas
/// leituras diferentes recebessem a mesma sequencia, o `ack` falharia em vez de descartar
/// a leitura errada em silencio.
[[nodiscard]] auto operator==(const Reading& lhs, const Reading& rhs) noexcept -> bool;

} // namespace dauercollect::domain
