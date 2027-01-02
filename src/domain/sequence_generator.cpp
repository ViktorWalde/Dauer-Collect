/// Responsibility: Maintain per-equipment strictly monotonic 64-bit sequence counters with
/// watermark recovery across restarts and overflow protection.
/// Role: specialist
/// Orchestrated by: acquisition, app/collector
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Domain

#include "dauercollect/domain/sequence_generator.hpp"

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"

#include <algorithm>
#include <limits>
#include <optional>
#include <stdexcept>

namespace dauercollect::domain {

auto SequenceGenerator::next(const Equipment& equipment) -> Reading::Sequence {
  // operator[] inserts zero when the equipment appears for the first time, so pre-increment
  // yields 1 on first use without a special "first time" branch.
  auto& last = last_by_equipment_[equipment];

  // Without this guard, `observe(..., UINT64_MAX)` followed by `next()` would silently wrap
  // to 0, violating sequence monotonicity (invariant 5).
  if (last == std::numeric_limits<Reading::Sequence>::max()) {
    throw std::overflow_error{"equipment sequence reached the 64-bit limit"};
  }

  return ++last;
}

auto SequenceGenerator::observe(const Equipment& equipment, Reading::Sequence sequence) -> void {
  auto& last = last_by_equipment_[equipment];

  // Maximum rather than assignment: queue replay may arrive out of order, and an older
  // sequence observed after a newer one must never move the counter backward.
  last = std::max(last, sequence);
}

auto SequenceGenerator::last_issued(const Equipment& equipment) const
    -> std::optional<Reading::Sequence> {
  const auto found = last_by_equipment_.find(equipment);

  if (found == last_by_equipment_.end() || found->second == 0) {
    return std::nullopt;
  }

  return found->second;
}

} // namespace dauercollect::domain
