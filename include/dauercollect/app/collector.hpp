#pragma once

#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/queue/reading_queue.hpp"
#include "dauercollect/uplink/reading_publisher.hpp"

#include <cstddef>

namespace dauercollect::app {

/// Resultado de um ciclo do coletor, para log e decisao de ritmo.
struct CycleReport final {
  /// Leituras tiradas da fonte e aceitas na fila neste ciclo.
  std::size_t collected{0};

  /// Leituras publicadas e confirmadas na fila neste ciclo.
  std::size_t published{0};

  /// A publicacao parou por falha do uplink (broker fora do ar, rede caida).
  bool uplink_failed{false};

  /// Leituras ainda pendentes na fila ao fim do ciclo.
  std::size_t backlog{0};
};

/// Caso de uso central: mover leituras da fonte para o broker sem perder nenhuma.
///
/// Nao conhece CAN, arquivo nem MQTT -- apenas as tres portas. E o que permite testar a
/// regra de negocio inteira com implementacoes em memoria, incluindo o caso que importa
/// (broker fora do ar), sem subir broker nem interface de rede.
///
/// A ordem das operacoes e a regra, nao detalhe de implementacao:
///
/// 1. a leitura entra na fila **antes** de qualquer tentativa de publicacao;
/// 2. `ack` so acontece **depois** de a publicacao ser confirmada;
/// 3. falha de publicacao **interrompe** o escoamento do ciclo.
///
/// O passo 3 e o menos obvio. Seguir tentando as proximas leituras depois de uma falha
/// entregaria fora de ordem e, com o broker fora do ar, gastaria uma tentativa por
/// leitura da fila inteira a cada ciclo. Parar na primeira falha preserva a ordem por
/// equipamento e transforma queda de rede em fila que cresce, que e o comportamento
/// documentado.
class Collector final {
public:
  Collector(acquisition::ReadingSource& source, queue::ReadingQueue& queue,
            uplink::ReadingPublisher& publisher) noexcept;

  /// Drena a fonte ate ela nao ter mais leitura disponivel agora.
  ///
  /// `max_readings` limita quantas leituras um unico ciclo aceita. Sem esse teto, uma
  /// fonte sempre pronta (rajada de CAN, ou replay) prenderia o ciclo indefinidamente e
  /// o coletor nunca chegaria a publicar.
  auto collect(std::size_t max_readings) -> std::size_t;

  /// Publica pendentes em ordem, confirmando cada uma so apos o sucesso.
  ///
  /// Para na primeira falha e devolve `false` em `uplink_failed`. `max_readings` evita
  /// que um backlog grande monopolize o ciclo depois que a rede volta.
  auto flush(std::size_t max_readings) -> CycleReport;

  /// Um ciclo completo: coletar e depois escoar.
  auto run_cycle(std::size_t max_readings) -> CycleReport;

private:
  acquisition::ReadingSource* source_;
  queue::ReadingQueue* queue_;
  uplink::ReadingPublisher* publisher_;
};

} // namespace dauercollect::app
