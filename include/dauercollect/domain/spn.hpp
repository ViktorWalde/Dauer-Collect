#pragma once

/// Responsibility: Provide a strongly typed J1939 Suspect Parameter Number (SPN) wrapper to
/// prevent confusing parameter identifiers with raw values or sequence counts.
/// Role: specialist
/// Orchestrated by: domain/reading, acquisition, serialization
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Domain

#include <cstdint>

namespace dauercollect::domain {

/// Strong identity for a J1939 parameter (SPN - Suspect Parameter Number).
///
/// Distinguishes a parameter number from an arbitrary integer so the compiler prevents
/// swapping an SPN with a raw value or another counter. Does not interpret or scale the
/// parameter; only identifies it.
class Spn final {
public:
  using Value = std::uint32_t;

  explicit constexpr Spn(Value value) noexcept : value_{value} {}

  /// Underlying SPN number, untransformed.
  [[nodiscard]] constexpr auto value() const noexcept -> Value { return value_; }

private:
  Value value_;
};

/// Value equality: two SPNs are equal when they identify the same parameter.
[[nodiscard]] constexpr auto operator==(Spn lhs, Spn rhs) noexcept -> bool {
  return lhs.value() == rhs.value();
}

} // namespace dauercollect::domain
