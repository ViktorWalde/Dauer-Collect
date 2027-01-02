#pragma once

/// Responsibility: Emit systemd-journald priority-prefixed log lines to stderr with an
/// optional debug verbosity toggle.
/// Role: specialist
/// Orchestrated by: app/collector, apps/dauercollect
/// Criticality: degraded [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Platform

#include <cstdint>
#include <string_view>

namespace dauercollect::platform {

/// Log severity levels matching the numeric priorities understood by systemd-journald.
enum class LogLevel : std::uint8_t {
  Error = 3,
  Warning = 4,
  Info = 6,
  Debug = 7,
};

/// Writes a single log line to stderr in the format systemd-journald classifies.
///
/// Two decisions:
///
/// - **stderr, not a custom log file.** Under systemd, stderr already flows to the journal
///   with rotation, timestamps, and size caps handled. A custom file would reinvent all of
///   that worse and become the next disk-space hazard on an embedded device.
/// - **`<N>` prefix.** This is the convention journald uses to extract line priority, so
///   `journalctl -p err` works without any logging library. Outside systemd, the prefix is
///   just a few harmless characters at the start of the line.
auto log(LogLevel level, std::string_view message) -> void;

auto log_error(std::string_view message) -> void;
auto log_warning(std::string_view message) -> void;
auto log_info(std::string_view message) -> void;

/// Enables or disables debug log output (disabled by default).
auto set_debug_enabled(bool enabled) noexcept -> void;
auto log_debug(std::string_view message) -> void;

} // namespace dauercollect::platform
