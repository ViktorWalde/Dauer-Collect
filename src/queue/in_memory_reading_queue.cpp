#include "dauercollect/queue/in_memory_reading_queue.hpp"

#include "dauercollect/domain/reading.hpp"

#include <cstddef>
#include <optional>
#include <utility>

namespace dauercollect::queue {

auto InMemoryReadingQueue::push(domain::Reading reading) -> void {
  pending_.push_back(std::move(reading));
}

auto InMemoryReadingQueue::peek() const -> std::optional<domain::Reading> {
  if (pending_.empty()) {
    return std::nullopt;
  }

  return pending_.front();
}

auto InMemoryReadingQueue::ack(const domain::Reading& reading) -> void {
  // Confirma apenas a frente, e apenas se for a mesma leitura. Um `ack` fora de ordem
  // significa que o chamador publicou algo que a fila nao entregou: apagar a frente
  // assim mesmo perderia uma leitura aceita, que e o unico erro que este projeto trata
  // como inaceitavel. Ignorar mantem a leitura pendente e o proximo ciclo a reapresenta.
  if (!pending_.empty() && pending_.front() == reading) {
    pending_.pop_front();
  }
}

auto InMemoryReadingQueue::depth() const noexcept -> std::size_t {
  return pending_.size();
}

} // namespace dauercollect::queue
