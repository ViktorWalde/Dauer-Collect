#pragma once

/// Responsibility: Coordinate each collection cycle across the acquisition, queue, and
/// uplink ports, enforcing persist-before-publish, ack-after-publish, and stop-on-failure
/// ordering invariants.
/// Role: coordinator
/// Orchestrated by: apps/dauercollect
/// Criticality: data, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Application

#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/queue/reading_queue.hpp"
#include "dauercollect/uplink/reading_publisher.hpp"

#include <cstddef>

namespace dauercollect::app {

/// Summary of one collector cycle, used for logging and pacing decisions.
struct CycleReport final {
  /// Readings drained from the source and accepted into the queue in this cycle.
  std::size_t collected{0};

  /// Readings published and acknowledged in the queue in this cycle.
  std::size_t published{0};

  /// True when flushing stopped due to an uplink failure (broker offline or network down).
  bool uplink_failed{false};

  /// Readings still pending in the queue at the end of the cycle.
  std::size_t backlog{0};
};

/// Core use case: move readings from source to broker without losing any accepted reading.
///
/// Knows nothing about CAN, files, or MQTT -- only the three ports. This enables testing the
/// entire business workflow with in-memory implementations, including the primary failure
/// mode (offline broker), without running a broker or network interface.
///
/// The ordering of operations is the invariant, not an implementation detail:
///
/// 1. a reading enters the queue **before** any publication attempt;
/// 2. `ack` happens only **after** publication is confirmed;
/// 3. publication failure **halts** flushing for the remainder of the cycle.
///
/// Step 3 is the least obvious. Continuing to publish subsequent readings after a failure
/// would deliver out of order and, with an offline broker, waste a connection attempt on
/// every queued reading every cycle. Stopping on the first failure preserves per-equipment
/// ordering and turns network outages into bounded queue growth, which is the documented
/// behavior.
class Collector final {
public:
  Collector(acquisition::ReadingSource& source, queue::ReadingQueue& queue,
            uplink::ReadingPublisher& publisher) noexcept;

  /// Drains the source until no more readings are available right now.
  ///
  /// `max_readings` caps how many readings a single cycle accepts. Without this bound, an
  /// always-ready source (CAN burst or replay) would starve publication indefinitely.
  auto collect(std::size_t max_readings) -> std::size_t;

  /// Publishes pending readings in FIFO order, acknowledging each only after confirmation.
  ///
  /// Stops on the first failure and sets `uplink_failed = true`. `max_readings` prevents a
  /// large recovered backlog from monopolizing the cycle once connectivity returns.
  auto flush(std::size_t max_readings) -> CycleReport;

  /// Executes one full cycle: collect, then flush.
  auto run_cycle(std::size_t max_readings) -> CycleReport;

private:
  acquisition::ReadingSource* source_;
  queue::ReadingQueue* queue_;
  uplink::ReadingPublisher* publisher_;
};

} // namespace dauercollect::app
