#pragma once

/// Responsibility: Provide an in-memory FIFO implementation of `ReadingQueue` for
/// deterministic unit testing and diskless bench execution.
/// Role: specialist
/// Orchestrated by: app/collector, tests
/// Criticality: data [provisional]
/// Documented in: docs/engineering/08-responsibilities.md, section 2.5

#include "dauercollect/domain/reading.hpp"
#include "dauercollect/queue/reading_queue.hpp"

#include <cstddef>
#include <deque>
#include <optional>

namespace dauercollect::queue {

/// In-memory reading queue with no persistence.
///
/// Exists for two reasons, neither of which is production use: it gives tests of higher
/// layers a real implementation of the port (rather than a stub that only pretends to follow
/// the contract), and it enables running the collector without disk during bench work.
///
/// Restarting the process loses everything stored here. Callers that require the guarantee
/// of never losing an accepted reading must use `JournalReadingQueue`.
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
