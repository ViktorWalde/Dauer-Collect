/// Responsibility: Compute IEEE 802.3 CRC-32 checksums over arbitrary byte sequences to detect
/// torn or corrupted on-disk journal records.
/// Role: specialist
/// Orchestrated by: queue/journal_format
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Durable Queue

#include "dauercollect/platform/crc32.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace dauercollect::platform {
namespace {

constexpr std::uint32_t reflected_polynomial = 0xEDB88320U;
constexpr std::size_t table_size = 256;

/// Byte lookup table generated at compile time.
///
/// `consteval` instead of a literal table pasted into the file: the polynomial stays visible
/// and auditable, with no 256 magic constants that nobody can review.
consteval auto build_table() -> std::array<std::uint32_t, table_size> {
  std::array<std::uint32_t, table_size> table{};

  for (std::size_t index = 0; index < table_size; ++index) {
    auto remainder = static_cast<std::uint32_t>(index);

    for (int bit = 0; bit < 8; ++bit) {
      const bool is_set = (remainder & 1U) != 0U;
      remainder >>= 1U;

      if (is_set) {
        remainder ^= reflected_polynomial;
      }
    }

    // Index is bounded by the loop itself and the function is `consteval`: any out-of-bounds
    // access would be a compile-time error rather than runtime UB.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
    table[index] = remainder;
  }

  return table;
}

constexpr auto crc_table = build_table();

} // namespace

auto crc32(std::string_view data) noexcept -> std::uint32_t {
  std::uint32_t remainder = 0xFFFFFFFFU;

  for (const char character : data) {
    const auto byte = static_cast<std::uint8_t>(character);
    const auto index = static_cast<std::uint8_t>(remainder ^ byte);

    // `index` is a `std::uint8_t` and the table has 256 entries: the type guarantees the
    // bound, and `at()` would pay a per-byte bounds check to reject an impossible condition.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-constant-array-index)
    remainder = crc_table[index] ^ (remainder >> 8U);
  }

  return remainder ^ 0xFFFFFFFFU;
}

} // namespace dauercollect::platform
