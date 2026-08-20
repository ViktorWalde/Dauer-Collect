#include "dauercollect/app/collector.hpp"

#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/queue/reading_queue.hpp"
#include "dauercollect/uplink/reading_publisher.hpp"

#include <cstddef>
#include <utility>

namespace dauercollect::app {

Collector::Collector(acquisition::ReadingSource& source, queue::ReadingQueue& queue,
                     uplink::ReadingPublisher& publisher) noexcept
    : source_{&source}, queue_{&queue}, publisher_{&publisher} {}

auto Collector::collect(std::size_t max_readings) -> std::size_t {
  std::size_t collected = 0;

  while (collected < max_readings) {
    auto reading = source_->next_reading();

    if (!reading.has_value()) {
      break;
    }

    queue_->push(*std::move(reading));
    ++collected;
  }

  return collected;
}

auto Collector::flush(std::size_t max_readings) -> CycleReport {
  CycleReport report;

  while (report.published < max_readings) {
    const auto pending = queue_->peek();

    if (!pending.has_value()) {
      break;
    }

    if (!publisher_->publish(*pending)) {
      report.uplink_failed = true;
      break;
    }

    // `ack` depois do sucesso, e so aqui. Uma queda entre publicar e confirmar
    // reapresenta esta leitura no proximo boot -- duplicata, que o consumidor resolve
    // por sequencia. A ordem inversa transformaria a mesma queda em perda definitiva.
    queue_->ack(*pending);
    ++report.published;
  }

  report.backlog = queue_->depth();
  return report;
}

auto Collector::run_cycle(std::size_t max_readings) -> CycleReport {
  const std::size_t collected = collect(max_readings);
  CycleReport report = flush(max_readings);
  report.collected = collected;

  return report;
}

} // namespace dauercollect::app
