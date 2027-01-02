/// Responsibility: Parse canonical unsigned decimal and fixed-width hexadecimal integers
/// without locale dependence, leading-zero ambiguity, or silent narrowing.
/// Role: specialist
/// Orchestrated by: serialization, queue/journal_format, app/config
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Platform

#include "dauercollect/platform/number_scanning.hpp"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <system_error>

namespace dauercollect::platform {

auto scan_unsigned(std::string_view text, int base) noexcept -> std::optional<ScannedNumber> {
  if (text.empty()) {
    return std::nullopt;
  }

  std::uint64_t value = 0;
  const char* const begin = text.data();
  // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  const char* const end = begin + text.size();
  const auto [stop, error] = std::from_chars(begin, end, value, base);

  // `stop == begin` covers text that does not even begin with a digit;
  // `errc::result_out_of_range` covers overflow, which `from_chars` reports instead of
  // truncating.
  if (error != std::errc{} || stop == begin) {
    return std::nullopt;
  }

  const auto length = static_cast<std::size_t>(stop - begin);

  // Reject leading zeros: standalone `0` is valid, `007` is not. Without this check, one
  // record could have multiple valid spellings and byte-level journal comparisons would lose
  // meaning.
  if (length > 1 && text.front() == '0') {
    return std::nullopt;
  }

  return ScannedNumber{.value = value, .length = length};
}

auto parse_fixed_hex(std::string_view text, std::uint32_t& target) noexcept -> bool {
  constexpr std::size_t max_digits = 8; // 32 bits

  if (text.empty() || text.size() > max_digits) {
    return false;
  }

  std::uint32_t value = 0;

  for (const char character : text) {
    // Hand-written ASCII digit decoding instead of `std::isxdigit`: `<cctype>` functions
    // depend on the active locale and accept `int`, making negative `char` values a classic
    // source of undefined behavior.
    std::uint32_t digit = 0;

    if (character >= '0' && character <= '9') {
      digit = static_cast<std::uint32_t>(character - '0');
    } else if (character >= 'a' && character <= 'f') {
      digit = static_cast<std::uint32_t>(character - 'a') + 10U;
    } else if (character >= 'A' && character <= 'F') {
      digit = static_cast<std::uint32_t>(character - 'A') + 10U;
    } else {
      return false;
    }

    value = (value << 4U) | digit;
  }

  target = value;
  return true;
}

} // namespace dauercollect::platform
