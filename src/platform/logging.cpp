/// Responsibility: Emit systemd-journald priority-prefixed log lines to stderr with an
/// optional debug verbosity toggle.
/// Role: specialist
/// Orchestrated by: app/collector, apps/dauercollect
/// Criticality: degraded [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Platform

#include "dauercollect/platform/logging.hpp"

#include <iostream>
#include <string_view>

namespace dauercollect::platform {
namespace {

/// Debug state behind an accessor instead of a namespace-scope variable.
///
/// A mutable global static initializes before `main` and is visible to the entire file; a
/// function-local static initializes on first call and can only be touched by these two
/// functions, matching the exact scope this state needs.
[[nodiscard]] auto debug_flag() noexcept -> bool& {
  static bool enabled = false;
  return enabled;
}

} // namespace

auto log(LogLevel level, std::string_view message) -> void {
  // Single stream insertion rather than chained `<<` calls: under multiple threads, chained
  // insertions interleave fragments from different lines and make logs unreadable precisely
  // when activity peaks.
  std::clog << ('<' + std::to_string(static_cast<int>(level)) + '>' + std::string{message} + '\n');
}

auto log_error(std::string_view message) -> void {
  log(LogLevel::Error, message);
}

auto log_warning(std::string_view message) -> void {
  log(LogLevel::Warning, message);
}

auto log_info(std::string_view message) -> void {
  log(LogLevel::Info, message);
}

auto set_debug_enabled(bool enabled) noexcept -> void {
  debug_flag() = enabled;
}

auto log_debug(std::string_view message) -> void {
  if (debug_flag()) {
    log(LogLevel::Debug, message);
  }
}

} // namespace dauercollect::platform
