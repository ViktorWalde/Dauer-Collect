#pragma once

/// Responsibility: Parse, validate, and document command-line configuration flags before any
/// system resource is opened, accumulating all syntax and semantic errors together.
/// Role: specialist
/// Orchestrated by: apps/dauercollect
/// Criticality: availability, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Application

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace dauercollect::app {

/// Telemetry acquisition source selection.
enum class SourceKind : std::uint8_t {
  /// Synthetic J1939 frames without a physical bus. For bench testing and demos.
  Simulated,

  /// Real CAN bus via SocketCAN (`can0` in the field, `vcan0` on the bench).
  SocketCan,
};

/// Complete process configuration, resolved before opening any external resource.
///
/// Every field has a usable default: running `dauercollect_app` with no arguments starts a
/// working collector using the simulated source. A field binary that demands ten flags just
/// to boot is one nobody can diagnose at 2 a.m.
struct Config final {
  SourceKind source{SourceKind::Simulated};
  std::string can_interface{"vcan0"};

  std::string fleet{"fazenda-norte"};
  std::string equipment{"colheitadeira-01"};

  std::filesystem::path journal_path{"dauercollect.journal"};
  bool sync_on_write{true};

  std::string broker_host{"127.0.0.1"};
  std::uint16_t broker_port{1883};
  std::string client_id{"dauercollect"};
  std::string username;
  std::string password;

  /// Sleep duration between idle cycles.
  std::chrono::milliseconds cycle_interval{200};

  /// Maximum readings collected and published per cycle.
  std::size_t max_readings_per_cycle{256};

  /// Exit after this many cycles; zero runs until a shutdown signal is received.
  /// Allows end-to-end checks to terminate cleanly without killing the process externally.
  std::size_t max_cycles{0};

  bool debug{false};
};

/// Result of parsing command-line arguments.
struct ConfigResult final {
  /// Populated when arguments are valid and the process should run.
  std::optional<Config> config;

  /// Text to print: error diagnostics when `config` is empty, or help text when requested.
  std::string message;

  /// True when `--help` was requested: print `message` and exit with success.
  bool help_requested{false};
};

/// Parses command-line arguments (excluding the program name).
///
/// Returns errors rather than throwing: invalid flags are user input errors, where the right
/// response is an actionable diagnostic plus usage text, not an unhandled exception.
[[nodiscard]] auto parse_config(std::span<const std::string_view> arguments) -> ConfigResult;

/// Help text listing all CLI options and their defaults.
[[nodiscard]] auto usage_text() -> std::string;

} // namespace dauercollect::app
