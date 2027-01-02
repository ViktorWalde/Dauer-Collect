#pragma once

/// Responsibility: Define the uplink port interface for attempting telemetry publication and
/// reporting delivery confirmation without leaking transport exceptions to the collector.
/// Role: port
/// Orchestrated by: app/collector
/// Criticality: data, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section MQTT Contract

#include "dauercollect/domain/reading.hpp"

namespace dauercollect::uplink {

/// Uplink port: publishes readings out of the collector (e.g., to an MQTT broker).
///
/// Attempts to deliver a single reading and reports whether delivery succeeded. Callers only
/// remove a reading from the queue (`ack`) after `publish` returns `true`. An offline broker
/// must return `false`, never terminate the process.
class ReadingPublisher {
public:
  ReadingPublisher() = default;
  ReadingPublisher(const ReadingPublisher&) = delete;
  ReadingPublisher(ReadingPublisher&&) = delete;
  auto operator=(const ReadingPublisher&) -> ReadingPublisher& = delete;
  auto operator=(ReadingPublisher&&) -> ReadingPublisher& = delete;
  virtual ~ReadingPublisher() = default;

  /// Returns `true` if delivery was confirmed; `false` on failure (e.g., broker offline).
  [[nodiscard]] virtual auto publish(const domain::Reading& reading) -> bool = 0;
};

} // namespace dauercollect::uplink
