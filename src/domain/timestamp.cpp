/// Responsibility: Format and strictly parse UTC ISO 8601 millisecond timestamps with range
/// validation against representable `system_clock` bounds.
/// Role: specialist
/// Orchestrated by: domain/reading, serialization
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Domain

#include "dauercollect/domain/timestamp.hpp"

#include <chrono>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>

namespace dauercollect::domain {
namespace {

/// Exact length of `YYYY-MM-DDThh:mm:ss.mmmZ`, the only format accepted by the contract.
constexpr std::size_t iso8601_length = 24;

/// Parses a block of exact ASCII digits without allocating or depending on `std::locale`.
[[nodiscard]] auto parse_digits(std::string_view part) noexcept -> std::optional<unsigned> {
  if (part.empty()) {
    return std::nullopt;
  }

  unsigned value = 0;

  for (const char character : part) {
    if (character < '0' || character > '9') {
      return std::nullopt;
    }

    value = (value * 10U) + static_cast<unsigned>(character - '0');
  }

  return value;
}

} // namespace

auto format_iso8601_utc(Timestamp timestamp) -> std::string {
  // floor rather than round or cast: truncating downward guarantees the formatted instant is
  // never later than the acquisition instant, including before the epoch where integer
  // division would round in the wrong direction (into the future).
  const auto truncated = std::chrono::floor<std::chrono::milliseconds>(timestamp);

  // The type carries precision: formatting a `sys_time<milliseconds>` with %T produces
  // exactly three zero-padded fractional digits without manual string assembly. `sys_time`
  // is always UTC by definition, so the host timezone never interferes.
  return std::format("{:%FT%TZ}", truncated);
}

auto parse_iso8601_utc(std::string_view text) -> std::optional<Timestamp> {
  // Check exact `YYYY-MM-DDThh:mm:ss.mmmZ` shape before constructing the date: rejects
  // non-UTC offsets (`+03:00`), differing precision, spaces, or garbage without allocating
  // an `istringstream` or relying on the global `std::locale`.
  if (text.size() != iso8601_length || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
      text[13] != ':' || text[16] != ':' || text[19] != '.' || text[23] != 'Z') {
    return std::nullopt;
  }

  const auto year = parse_digits(text.substr(0, 4));
  const auto month = parse_digits(text.substr(5, 2));
  const auto day = parse_digits(text.substr(8, 2));
  const auto hour = parse_digits(text.substr(11, 2));
  const auto minute = parse_digits(text.substr(14, 2));
  const auto second = parse_digits(text.substr(17, 2));
  const auto millisecond = parse_digits(text.substr(20, 3));

  if (!year.has_value() || !month.has_value() || !day.has_value() || !hour.has_value() ||
      !minute.has_value() || !second.has_value() || !millisecond.has_value()) {
    return std::nullopt;
  }

  if (*hour > 23U || *minute > 59U || *second > 59U || *millisecond > 999U) {
    return std::nullopt;
  }

  const std::chrono::year_month_day calendar_date{
      std::chrono::year{static_cast<int>(*year)},
      std::chrono::month{*month},
      std::chrono::day{*day},
  };

  if (!calendar_date.ok()) {
    return std::nullopt;
  }

  const auto parsed = std::chrono::time_point_cast<std::chrono::milliseconds>(
                          std::chrono::sys_days{calendar_date}) +
                      std::chrono::hours{*hour} + std::chrono::minutes{*minute} +
                      std::chrono::seconds{*second} + std::chrono::milliseconds{*millisecond};

  // The format permits years 0000..9999, but `Timestamp` is a `system_clock::time_point`,
  // which on libstdc++ counts 64-bit nanoseconds and covers only 1677 through 2262.
  // Converting outside that range overflows `int64_t` (UB), which in practice wrapped into a
  // plausible instant (`0000-01-01` became `1753-08-29`). Discovered by the
  // `reading_roundtrip` fuzz target and confirmed under UBSan. Nothing written by this
  // program falls outside the range, so anything here is a tampered record and is rejected.
  constexpr auto earliest = std::chrono::ceil<std::chrono::milliseconds>(Timestamp::min());
  constexpr auto latest = std::chrono::floor<std::chrono::milliseconds>(Timestamp::max());

  if (parsed < earliest || parsed > latest) {
    return std::nullopt;
  }

  return Timestamp{parsed};
}

} // namespace dauercollect::domain
