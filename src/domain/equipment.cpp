/// Responsibility: Enforce a safe ASCII identifier alphabet for fleet and equipment names so
/// MQTT topics and JSON fields never require escaping or risk wildcard injection.
/// Role: specialist
/// Orchestrated by: domain/reading, domain/sequence_generator, acquisition, serialization, app
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Domain

#include "dauercollect/domain/equipment.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace dauercollect::domain {
namespace {

/// Allowed alphabet for each part of the identity.
///
/// Allowlist rather than denylist: blocking only known dangerous characters (`/`, `+`, `#`)
/// would let spaces, quotes, null bytes, and arbitrary UTF-8 slip through, each becoming a
/// different problem one layer down. With an allowlist, a new character is admitted only by
/// explicit decision.
[[nodiscard]] auto is_allowed(char character) noexcept -> bool {
  const bool is_lower = character >= 'a' && character <= 'z';
  const bool is_upper = character >= 'A' && character <= 'Z';
  const bool is_digit = character >= '0' && character <= '9';
  const bool is_separator = character == '-' || character == '_' || character == '.';

  return is_lower || is_upper || is_digit || is_separator;
}

[[nodiscard]] auto is_valid_part(std::string_view value) noexcept -> bool {
  return !value.empty() && std::ranges::all_of(value, is_allowed);
}

} // namespace

Equipment::Equipment(std::string fleet, std::string id)
    : fleet_{std::move(fleet)}, id_{std::move(id)} {
  if (!is_valid_part(fleet_)) {
    throw std::invalid_argument{"equipment fleet must be a non-empty [A-Za-z0-9._-] identifier"};
  }

  if (!is_valid_part(id_)) {
    throw std::invalid_argument{"equipment id must be a non-empty [A-Za-z0-9._-] identifier"};
  }
}

auto Equipment::fleet() const noexcept -> const std::string& {
  return fleet_;
}

auto Equipment::id() const noexcept -> const std::string& {
  return id_;
}

auto Equipment::topic_name() const -> std::string {
  return fleet_ + "/" + id_;
}

auto operator==(const Equipment& lhs, const Equipment& rhs) noexcept -> bool {
  return lhs.fleet() == rhs.fleet() && lhs.id() == rhs.id();
}

auto operator<(const Equipment& lhs, const Equipment& rhs) noexcept -> bool {
  if (lhs.fleet() != rhs.fleet()) {
    return lhs.fleet() < rhs.fleet();
  }

  return lhs.id() < rhs.id();
}

} // namespace dauercollect::domain
