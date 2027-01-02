#pragma once

/// Responsibility: Define the acquisition port interface that delivers the next available
/// domain reading independent of the underlying CAN or simulated source.
/// Role: port
/// Orchestrated by: app/collector
/// Criticality: data, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Acquisition

#include "dauercollect/domain/reading.hpp"

#include <optional>

namespace dauercollect::acquisition {

/// Acquisition port: source of readings independent of origin (real CAN bus or simulator).
///
/// Delivers the next available reading, if any. Concrete adapters live at the boundary;
/// domain and application code depend only on this interface.
class ReadingSource {
public:
  ReadingSource() = default;
  ReadingSource(const ReadingSource&) = delete;
  ReadingSource(ReadingSource&&) = delete;
  auto operator=(const ReadingSource&) -> ReadingSource& = delete;
  auto operator=(ReadingSource&&) -> ReadingSource& = delete;
  virtual ~ReadingSource() = default;

  /// Next available reading, or `std::nullopt` when no reading is available right now.
  [[nodiscard]] virtual auto next_reading() -> std::optional<domain::Reading> = 0;

  /// Returns true when frames may still be pending to read without pausing the loop.
  ///
  /// Prevents a cycle that discarded ignored frames or hit its per-batch limit from sleeping
  /// while the kernel socket buffer continues accumulating valid frames (N-03).
  [[nodiscard]] virtual auto has_pending_data() const noexcept -> bool { return false; }
};

} // namespace dauercollect::acquisition
