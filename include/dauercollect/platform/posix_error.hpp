#pragma once

/// Responsibility: Translate Linux/POSIX errno values into portable non-blocking checks and
/// human-readable error descriptions without duplicating errno formatting across adapters.
/// Role: specialist
/// Orchestrated by: acquisition, queue, uplink
/// Criticality: availability [provisional]
/// Documented in: docs/engineering/08-responsibilities.md, section 2

#include <cerrno>
#include <cstring>
#include <format>
#include <string>
#include <string_view>

namespace dauercollect::platform {

/// Returns true when `error` means "no data available right now" on a non-blocking socket.
///
/// POSIX permits `EAGAIN` and `EWOULDBLOCK` to share the same numeric value, and on Linux
/// they do. Writing `error == EAGAIN || error == EWOULDBLOCK` triggers `-Wlogical-op`
/// under `-Werror`; the `#if` keeps both checks where they differ and avoids the duplicate
/// branch where they are identical.
[[nodiscard]] constexpr auto is_would_block(int error) noexcept -> bool {
#if EAGAIN == EWOULDBLOCK
  return error == EAGAIN;
#else
  return error == EAGAIN || error == EWOULDBLOCK;
#endif
}

/// Formats a consistent diagnostic message for a failed POSIX system call.
[[nodiscard]] inline auto format_posix_error(std::string_view action, std::string_view target,
                                             int error_code) -> std::string {
  return std::format("{} failed on '{}': {}", action, target, std::strerror(error_code));
}

} // namespace dauercollect::platform
