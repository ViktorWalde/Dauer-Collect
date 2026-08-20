#pragma once

#include "dauercollect/domain/reading.hpp"
#include "dauercollect/queue/reading_queue.hpp"

#include <cstddef>
#include <deque>
#include <optional>

namespace dauercollect::queue {

/// Fila de leituras em memoria, sem persistencia.
///
/// Existe por dois motivos, e nenhum deles e ser a fila de producao: da aos testes das
/// camadas de cima uma implementacao real da porta (em vez de um duble que so finge
/// concordar com o contrato), e permite rodar o coletor sem disco, util em bancada.
///
/// Reiniciar o processo perde tudo o que estiver aqui. Quem precisa da garantia de nao
/// perder leitura aceita usa `JournalReadingQueue`.
class InMemoryReadingQueue final : public ReadingQueue {
public:
  auto push(domain::Reading reading) -> void override;
  [[nodiscard]] auto peek() const -> std::optional<domain::Reading> override;
  auto ack(const domain::Reading& reading) -> void override;
  [[nodiscard]] auto depth() const noexcept -> std::size_t override;

private:
  std::deque<domain::Reading> pending_;
};

} // namespace dauercollect::queue
