#pragma once

#include "dauercollect/domain/reading.hpp"

#include <optional>

namespace dauercollect::acquisition {

/// Porta de aquisicao: fonte de leituras, independente da origem (CAN real, simulador).
///
/// Responsabilidade: entregar a proxima leitura disponivel, se houver. Adaptadores
/// concretos vivem na borda; dominio e aplicacao dependem apenas desta interface.
class ReadingSource {
public:
  ReadingSource() = default;
  ReadingSource(const ReadingSource&) = delete;
  ReadingSource(ReadingSource&&) = delete;
  auto operator=(const ReadingSource&) -> ReadingSource& = delete;
  auto operator=(ReadingSource&&) -> ReadingSource& = delete;
  virtual ~ReadingSource() = default;

  /// Proxima leitura, ou `std::nullopt` quando nao ha leitura disponivel agora.
  [[nodiscard]] virtual auto next_reading() -> std::optional<domain::Reading> = 0;
};

} // namespace dauercollect::acquisition
