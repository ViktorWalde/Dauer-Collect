#pragma once

/// Responsibility: Enforce a safe ASCII identifier alphabet for fleet and equipment names so
/// MQTT topics and JSON fields never require escaping or risk wildcard injection.
/// Role: specialist
/// Orchestrated by: domain/reading, domain/sequence_generator, acquisition, serialization, app
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Domain

#include <string>

namespace dauercollect::domain {

/// Identity of a piece of equipment within a fleet (farm/fleet + equipment).
///
/// Invariants, validated on construction: `fleet` and `id` are non-empty and contain only
/// ASCII letters, digits, `-`, `_`, and `.`. Constructing with invalid data throws
/// `std::invalid_argument` (external input error, not a programming error).
///
/// The alphabet restriction is not pedantry: the identity becomes an MQTT topic segment and
/// a value inside a JSON record. `/` would break the topic hierarchy, `+` and `#` would turn
/// a publish into a subscription wildcard, and quotes, backslashes, or control characters
/// would require escaping in every layer that touches the name. Restricting at the domain
/// boundary solves all three problems in one place.
class Equipment final {
public:
  /// Throws `std::invalid_argument` if `fleet` or `id` is empty or contains a forbidden
  /// character.
  Equipment(std::string fleet, std::string id);

  [[nodiscard]] auto fleet() const noexcept -> const std::string&;
  [[nodiscard]] auto id() const noexcept -> const std::string&;

  /// Topic segment `fleet/id`, safe by construction (neither part contains `/`).
  [[nodiscard]] auto topic_name() const -> std::string;

private:
  std::string fleet_;
  std::string id_;
};

/// Value equality: same fleet and same id.
[[nodiscard]] auto operator==(const Equipment& lhs, const Equipment& rhs) noexcept -> bool;

/// Lexicographical order by `fleet`, then by `id`.
///
/// Exists so `Equipment` can serve as an ordered map key (per-equipment sequence tracking)
/// without forcing each caller to invent its own string key.
[[nodiscard]] auto operator<(const Equipment& lhs, const Equipment& rhs) noexcept -> bool;

} // namespace dauercollect::domain
