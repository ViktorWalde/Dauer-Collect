#pragma once

#include "dauercollect/domain/reading.hpp"

namespace dauercollect::uplink {

/// Porta de uplink: publica leituras para fora do coletor (ex.: broker MQTT).
///
/// Responsabilidade: tentar entregar uma leitura e informar se conseguiu. Quem chama so
/// remove da fila (`ack`) apos `publish` retornar sucesso. Broker offline deve virar
/// falha (`false`), nunca derrubar o processo.
class ReadingPublisher {
public:
  ReadingPublisher() = default;
  ReadingPublisher(const ReadingPublisher&) = delete;
  ReadingPublisher(ReadingPublisher&&) = delete;
  auto operator=(const ReadingPublisher&) -> ReadingPublisher& = delete;
  auto operator=(ReadingPublisher&&) -> ReadingPublisher& = delete;
  virtual ~ReadingPublisher() = default;

  /// `true` se a publicacao foi confirmada; `false` se falhou (ex.: broker offline).
  [[nodiscard]] virtual auto publish(const domain::Reading& reading) -> bool = 0;
};

} // namespace dauercollect::uplink
