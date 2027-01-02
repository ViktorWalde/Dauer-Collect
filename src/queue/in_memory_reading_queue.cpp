/// Responsibility: Provide an in-memory FIFO implementation of `ReadingQueue` for
/// deterministic unit testing and diskless bench execution.
/// Role: specialist
/// Orchestrated by: app/collector, tests
/// Criticality: data [provisional]
/// Documented in: docs/engineering/08-responsibilities.md, section 2.5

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
  // Acknowledge only the front element and only if it matches `reading`. An out-of-order
  // `ack` means the caller published something the queue did not hand out: popping the front
  // anyway would lose an accepted reading, which is the one failure this project treats as
  // unacceptable. Ignoring it keeps the reading pending so the next cycle presents it again.
  if (!pending_.empty() && pending_.front() == reading) {
    pending_.pop_front();
  }
}

auto InMemoryReadingQueue::depth() const noexcept -> std::size_t {
  return pending_.size();
}

} // namespace dauercollect::queue
