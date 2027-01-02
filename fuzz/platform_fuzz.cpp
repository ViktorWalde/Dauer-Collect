// Target: platform utilities tested differentially against naive reference implementations.
//
// `scan_unsigned`, `parse_fixed_hex`, and `crc32` are small enough to pair with obvious,
// straightforward reference versions right here. The fuzzer searches for any input where the
// two disagree. Properties:
//   1. scan_unsigned == reference (base 10 and base 16), including leading-zero and overflow
//      rejection;
//   2. parse_fixed_hex == reference, and leaves `target` untouched on rejection;
//   3. crc32 == bit-by-bit CRC-32 with reflected polynomial 0xEDB88320;
//   4. parse_exact<uint16_t> rejects anything out of range rather than truncating.

#include "dauercollect/platform/crc32.hpp"
#include "dauercollect/platform/number_scanning.hpp"
#include "support/fuzz_input.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>

using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;
namespace platform = dauercollect::platform;

namespace {

[[nodiscard]] auto digit_value(char character) noexcept -> std::optional<std::uint32_t> {
  if (character >= '0' && character <= '9') {
    return static_cast<std::uint32_t>(character - '0');
  }
  if (character >= 'a' && character <= 'z') {
    return static_cast<std::uint32_t>(character - 'a') + 10U;
  }
  if (character >= 'A' && character <= 'Z') {
    return static_cast<std::uint32_t>(character - 'A') + 10U;
  }
  return std::nullopt;
}

/// Reference `scan_unsigned`: prefix of base digits, no leading zero, no overflow.
[[nodiscard]] auto reference_scan(std::string_view text, std::uint32_t base)
    -> std::optional<platform::ScannedNumber> {
  std::uint64_t value = 0;
  std::size_t length = 0;

  while (length < text.size()) {
    const auto digit = digit_value(text[length]);

    if (!digit.has_value() || *digit >= base) {
      break;
    }

    if (value > (std::numeric_limits<std::uint64_t>::max() - *digit) / base) {
      return std::nullopt; // overflow: reject, never truncate
    }

    value = (value * base) + *digit;
    ++length;
  }

  if (length == 0 || (length > 1 && text.front() == '0')) {
    return std::nullopt;
  }

  return platform::ScannedNumber{.value = value, .length = length};
}

[[nodiscard]] auto reference_crc32(std::string_view data) noexcept -> std::uint32_t {
  std::uint32_t crc = 0xFFFFFFFFU;

  for (const char character : data) {
    crc ^= static_cast<std::uint8_t>(character);

    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1U) != 0U ? (crc >> 1U) ^ 0xEDB88320U : crc >> 1U;
    }
  }

  return ~crc;
}

auto check_scan(std::string_view text, std::uint32_t base) -> void {
  const auto actual = platform::scan_unsigned(text, static_cast<int>(base));
  const auto expected = reference_scan(text, base);

  require(actual.has_value() == expected.has_value(), "scan_unsigned agrees with reference");

  if (actual.has_value() && expected.has_value()) {
    require(actual->value == expected->value && actual->length == expected->length,
            "scan_unsigned produces same value and length as reference");
  }
}

auto check_fixed_hex(std::string_view text) -> void {
  constexpr std::uint32_t sentinel = 0xDEADBEEFU;
  std::uint32_t target = sentinel;
  const bool accepted = platform::parse_fixed_hex(text, target);

  bool all_hex = !text.empty() && text.size() <= 8;
  std::uint32_t expected = 0;

  for (const char character : text) {
    const auto digit = digit_value(character);

    if (!digit.has_value() || *digit >= 16U) {
      all_hex = false;
      break;
    }

    expected = (expected << 4U) | *digit;
  }

  require(accepted == all_hex, "parse_fixed_hex accepts exactly 1 to 8 hex digits");
  require(accepted ? target == expected : target == sentinel,
          "parse_fixed_hex writes exact value on success or leaves target untouched");
}

auto check_parse_exact(std::string_view text) -> void {
  std::uint16_t target = 0;
  const bool accepted = platform::parse_exact(text, target);
  const auto scanned = reference_scan(text, 10);
  const bool expected = scanned.has_value() && scanned->length == text.size() &&
                        scanned->value <= std::numeric_limits<std::uint16_t>::max();

  require(accepted == expected,
          "parse_exact<uint16_t> consumes full text and only values that fit");

  if (accepted && scanned.has_value()) {
    require(target == scanned->value, "parse_exact<uint16_t> does not truncate");
  }
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): required by the libFuzzer entry-point ABI.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  const auto text = FuzzInput::as_string(std::span{data, size});

  check_scan(text, 10);
  check_scan(text, 16);
  check_fixed_hex(text);
  check_parse_exact(text);
  require(platform::crc32(text) == reference_crc32(text), "crc32 == bit-by-bit CRC-32");

  return 0;
}
