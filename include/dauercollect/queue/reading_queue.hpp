#pragma once

#include "dauercollect/domain/reading.hpp"

#include <cstddef>
#include <optional>

namespace dauercollect::queue {

/// Porta de fila: guarda leituras pendentes ate a publicacao ser confirmada.
///
/// Responsabilidade: ser a fonte de verdade do que ainda falta publicar. O contrato
/// separa observar (`peek`) de remover (`ack`): so se confirma a saida depois de o
/// uplink confirmar a entrega. Implementacoes podem ser em memoria ou duraveis em disco.
class ReadingQueue {
public:
  ReadingQueue() = default;
  ReadingQueue(const ReadingQueue&) = delete;
  ReadingQueue(ReadingQueue&&) = delete;
  auto operator=(const ReadingQueue&) -> ReadingQueue& = delete;
  auto operator=(ReadingQueue&&) -> ReadingQueue& = delete;
  virtual ~ReadingQueue() = default;

  /// Enfileira uma leitura aceita; uma vez aceita, nao pode ser perdida silenciosamente.
  virtual auto push(domain::Reading reading) -> void = 0;

  /// Le a proxima leitura pendente sem remove-la; `std::nullopt` se a fila estiver vazia.
  [[nodiscard]] virtual auto peek() const -> std::optional<domain::Reading> = 0;

  /// Remove da fila uma leitura ja confirmada pelo uplink.
  virtual auto ack(const domain::Reading& reading) -> void = 0;

  /// Quantidade de leituras pendentes (observabilidade de backlog).
  [[nodiscard]] virtual auto depth() const noexcept -> std::size_t = 0;
};

} // namespace dauercollect::queue
