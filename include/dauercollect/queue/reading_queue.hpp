#pragma once

/// Responsibility: Define the reading queue port interface separating peek from
/// acknowledgement so pending telemetry is never dropped before uplink confirmation.
/// Role: port
/// Orchestrated by: app/collector
/// Criticality: data, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Durable Queue

#include "dauercollect/domain/reading.hpp"

#include <cstddef>
#include <optional>

namespace dauercollect::queue {

/// Queue port: holds pending readings until publication is confirmed.
///
/// Serves as the source of truth for everything still awaiting publication. The contract
/// separates inspecting (`peek`) from removing (`ack`): an item is removed only after uplink
/// confirms delivery. Implementations may be in-memory or durable on disk.
class ReadingQueue {
public:
  ReadingQueue() = default;
  ReadingQueue(const ReadingQueue&) = delete;
  ReadingQueue(ReadingQueue&&) = delete;
  auto operator=(const ReadingQueue&) -> ReadingQueue& = delete;
  auto operator=(ReadingQueue&&) -> ReadingQueue& = delete;
  virtual ~ReadingQueue() = default;

  /// Enqueues an accepted reading; once accepted, it must never be silently lost.
  virtual auto push(domain::Reading reading) -> void = 0;

  /// Returns the next pending reading without removing it, or `std::nullopt` if empty.
  [[nodiscard]] virtual auto peek() const -> std::optional<domain::Reading> = 0;

  /// Removes a reading already confirmed by uplink.
  virtual auto ack(const domain::Reading& reading) -> void = 0;

  /// Number of pending readings (backlog observability).
  [[nodiscard]] virtual auto depth() const noexcept -> std::size_t = 0;
};

} // namespace dauercollect::queue
