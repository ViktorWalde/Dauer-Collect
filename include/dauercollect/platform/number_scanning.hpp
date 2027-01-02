#pragma once

/// Responsibility: Parse canonical unsigned decimal and fixed-width hexadecimal integers
/// without locale dependence, leading-zero ambiguity, or silent narrowing.
/// Role: specialist
/// Orchestrated by: serialization, queue/journal_format, app/config
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Platform

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace dauercollect::platform {

/// An unsigned number parsed from the beginning of a text slice, along with its byte length.
struct ScannedNumber final {
  std::uint64_t value{0};

  /// Number of characters consumed, letting the caller resume scanning without recounting.
  std::size_t length{0};
};

/// Scans an unsigned integer from the beginning of `text` in the given base.
///
/// Centralizes the three rejections that separate a canonical number from arbitrary text
/// starting with a digit, which `std::from_chars` alone allows:
///
/// - **no `+` or `-`**: a sign on a field declared unsigned indicates tampered input;
/// - **no leading zeros**: `007` and `7` represent the same value, and accepting both in the
///   journal would give a single record multiple wire representations;
/// - **no silent overflow**: values above 64 bits are rejected, not truncated.
///
/// Also isolates the pointer arithmetic required by `std::from_chars` to one place in the
/// codebase instead of repeating it at every parse site.
[[nodiscard]] auto scan_unsigned(std::string_view text, int base = 10) noexcept
    -> std::optional<ScannedNumber>;

/// Parses a fixed-width hexadecimal value, permitting required leading zeros.
///
/// Separate from `scan_unsigned` because the rules are opposite: in a fixed-width field,
/// `0000abcd` is the canonical spelling, whereas in a decimal record field `007` signals
/// corruption. A single parser mixing both rules would silently mishandle one of them.
[[nodiscard]] auto parse_fixed_hex(std::string_view text, std::uint32_t& target) noexcept -> bool;

/// Parses an unsigned integer that spans all of `text` and fits in `Integer`.
///
/// Type bounds matter: parsing a network port as `std::uint64_t` and truncating to 16 bits
/// would silently turn `--broker-port 70000` into port 4464.
template <typename Integer>
[[nodiscard]] auto parse_exact(std::string_view text, Integer& target) noexcept -> bool {
  const auto scanned = scan_unsigned(text);

  if (!scanned.has_value() || scanned->length != text.size()) {
    return false;
  }

  if (scanned->value > static_cast<std::uint64_t>(std::numeric_limits<Integer>::max())) {
    return false;
  }

  target = static_cast<Integer>(scanned->value);
  return true;
}

} // namespace dauercollect::platform
