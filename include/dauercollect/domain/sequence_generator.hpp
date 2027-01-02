#pragma once

/// Responsibility: Maintain per-equipment strictly monotonic 64-bit sequence counters with
/// watermark recovery across restarts and overflow protection.
/// Role: specialist
/// Orchestrated by: acquisition, app/collector
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Domain

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"

#include <map>
#include <optional>

namespace dauercollect::domain {

/// Monotonic, independent reading sequence generator per equipment.
///
/// Delivery is at-least-once: the consumer tolerates duplicates, but can only deduplicate if
/// every reading for an equipment carries a number that never repeats and never moves
/// backward. Separate counters per equipment prevent a silent machine from leaving gaps in
/// another machine's numbering.
///
/// The first issued sequence is 1; zero is reserved for "no sequence yet", allowing
/// `last_issued()` to distinguish "never issued" without an ambiguous sentinel value.
///
/// Not thread-safe: use one generator per acquisition thread, or provide external
/// synchronization. The alternative (per-equipment atomics) would pay synchronization cost
/// everywhere for a case the single-thread-per-source design does not produce.
class SequenceGenerator final {
public:
  /// Next sequence for this equipment, always strictly greater than all previously issued or
  /// observed values.
  [[nodiscard]] auto next(const Equipment& equipment) -> Reading::Sequence;

  /// Records a previously used sequence, raising the watermark if it is higher.
  ///
  /// Makes restarts safe: when reopening the durable queue, pending readings persisted
  /// before the crash pass through here so the new process continues numbering where the
  /// previous one stopped. Without this, restarting would re-issue already-published
  /// sequences and the consumer would discard fresh readings as duplicates.
  auto observe(const Equipment& equipment, Reading::Sequence sequence) -> void;

  /// Last issued or observed sequence for this equipment; empty if none has occurred.
  [[nodiscard]] auto last_issued(const Equipment& equipment) const
      -> std::optional<Reading::Sequence>;

private:
  std::map<Equipment, Reading::Sequence> last_by_equipment_;
};

} // namespace dauercollect::domain
