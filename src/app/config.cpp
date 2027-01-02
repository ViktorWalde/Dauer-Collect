/// Responsibility: Parse, validate, and document command-line configuration flags before any
/// system resource is opened, accumulating all syntax and semantic errors together.
/// Role: specialist
/// Orchestrated by: apps/dauercollect
/// Criticality: availability, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Application

#include "dauercollect/app/config.hpp"

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/platform/number_scanning.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace dauercollect::app {
namespace {

using platform::parse_exact;

/// Linux network interface name length limit (`IFNAMSIZ - 1`).
constexpr std::size_t max_interface_name_length = 15;

[[nodiscard]] auto make_error(std::string message) -> ConfigResult {
  return ConfigResult{
      .config = std::nullopt, .message = std::move(message), .help_requested = false};
}

[[nodiscard]] auto join_errors(const std::vector<std::string>& errors) -> std::string {
  std::string message;

  for (std::size_t index = 0; index < errors.size(); ++index) {
    if (index > 0) {
      message.push_back('\n');
    }

    message += errors[index];
  }

  return message;
}

/// Options that require a following value argument.
///
/// Separates two failures that look similar on the command line but mean completely
/// different things to the operator: trailing `--fleet` is a valid option missing its value,
/// whereas trailing `--flet` is a typo. Without this allowlist, a "missing value" check
/// would fire first for both, sending a user with a typo looking for a missing argument
/// instead of the misspelled flag.
///
/// Kept in sync with the branch chain below. If the two ever diverge, an option omitted here
/// is rejected as unknown -- a visible failure rather than silently misreading a value.
[[nodiscard]] auto takes_value(std::string_view argument) noexcept -> bool {
  constexpr std::array<std::string_view, 13> options_with_value{
      "--source",
      "--can-interface",
      "--fleet",
      "--equipment",
      "--journal",
      "--broker-host",
      "--broker-port",
      "--client-id",
      "--username",
      "--password",
      "--max-readings",
      "--max-cycles",
      "--cycle-interval-ms",
  };

  return std::ranges::find(options_with_value, argument) != options_with_value.end();
}

} // namespace

auto usage_text() -> std::string {
  return R"(dauercollect - CAN/J1939 telemetry collector with durable queue

Usage: dauercollect_app [options]

Reading source:
  --source <simulated|socketcan>  frame source                  (default: simulated)
  --can-interface <name>          SocketCAN interface           (default: vcan0)

Identity:
  --fleet <name>                  fleet/farm identifier         (default: fazenda-norte)
  --equipment <name>              equipment identifier          (default: colheitadeira-01)

Durable queue:
  --journal <path>                journal file path             (default: dauercollect.journal)
  --no-sync                       skip fsync per record (bench use only)

MQTT uplink:
  --broker-host <host>            broker address                (default: 127.0.0.1)
  --broker-port <port>            broker port                   (default: 1883)
  --client-id <id>                MQTT client identifier        (default: dauercollect)
  --username <user>               MQTT username                 (default: empty)
  --password <pass>               MQTT password                 (default: empty)

Pacing:
  --cycle-interval-ms <ms>        sleep between idle cycles     (default: 200)
  --max-readings <n>              max readings per cycle        (default: 256)
  --max-cycles <n>                exit after n cycles; 0 = unlimited

Diagnostics:
  --debug                         enable debug logging
  --help                          show this help message
)";
}

auto parse_config(std::span<const std::string_view> arguments) -> ConfigResult {
  Config config;
  std::vector<std::string> errors;

  for (std::size_t index = 0; index < arguments.size(); ++index) {
    const std::string_view argument = arguments[index];

    if (argument == "--help" || argument == "-h") {
      return ConfigResult{.config = std::nullopt, .message = usage_text(), .help_requested = true};
    }

    if (argument == "--debug") {
      config.debug = true;
      continue;
    }

    if (argument == "--no-sync") {
      config.sync_on_write = false;
      continue;
    }

    // Check option name before value: only demand a value for a recognized option.
    if (!takes_value(argument)) {
      errors.push_back(std::format("unknown option: '{}'", argument));
      continue;
    }

    // Every option below takes a value. Checking for the next argument once avoids repeating
    // the same bounds check in every branch -- and prevents accidentally reading past the end.
    if (index + 1 >= arguments.size()) {
      errors.push_back(std::format("option '{}' requires a value", argument));
      continue;
    }

    const std::string_view value = arguments[++index];

    if (argument == "--source") {
      if (value == "simulated") {
        config.source = SourceKind::Simulated;
      } else if (value == "socketcan") {
        config.source = SourceKind::SocketCan;
      } else {
        errors.push_back(std::format("unknown source: '{}'", value));
      }

      continue;
    }

    if (argument == "--can-interface") {
      config.can_interface = value;
    } else if (argument == "--fleet") {
      config.fleet = value;
    } else if (argument == "--equipment") {
      config.equipment = value;
    } else if (argument == "--journal") {
      config.journal_path = value;
    } else if (argument == "--broker-host") {
      config.broker_host = value;
    } else if (argument == "--client-id") {
      config.client_id = value;
    } else if (argument == "--username") {
      config.username = value;
    } else if (argument == "--password") {
      config.password = value;
    } else if (argument == "--broker-port") {
      std::uint16_t port = 0;

      if (!parse_exact(value, port) || port == 0) {
        errors.push_back(std::format("invalid port: '{}'", value));
      } else {
        config.broker_port = port;
      }
    } else if (argument == "--max-readings") {
      std::size_t max_readings = 0;

      if (!parse_exact(value, max_readings) || max_readings == 0) {
        errors.push_back(
            std::format("--max-readings requires a positive integer, got '{}'", value));
      } else {
        config.max_readings_per_cycle = max_readings;
      }
    } else if (argument == "--max-cycles") {
      std::size_t max_cycles = 0;

      if (!parse_exact(value, max_cycles)) {
        errors.push_back(std::format("--max-cycles requires an integer, got '{}'", value));
      } else {
        config.max_cycles = max_cycles;
      }
    } else if (argument == "--cycle-interval-ms") {
      std::uint32_t milliseconds = 0;

      if (!parse_exact(value, milliseconds)) {
        errors.push_back(std::format("--cycle-interval-ms requires an integer, got '{}'", value));
      } else {
        config.cycle_interval = std::chrono::milliseconds{milliseconds};
      }
    } else {
      errors.push_back(std::format("unknown option: '{}'", argument));
    }
  }

  // Semantic and cross-field validations (RF-34, D-14, N-09): catch unusable configuration
  // before opening any OS resource, reporting all issues at once.
  if (config.journal_path.empty()) {
    errors.emplace_back("--journal must not be empty");
  }

  if (config.broker_host.empty()) {
    errors.emplace_back("--broker-host must not be empty");
  }

  if (config.can_interface.empty() || config.can_interface.size() > max_interface_name_length) {
    errors.push_back(
        std::format("invalid --can-interface '{}': must be between 1 and {} characters",
                    config.can_interface, max_interface_name_length));
  }

  if (!config.password.empty() && config.username.empty()) {
    errors.emplace_back("--password requires --username (MQTT 3.1.1 forbids password without "
                        "username)");
  }

  try {
    static_cast<void>(domain::Equipment{config.fleet, config.equipment});
  } catch (const std::invalid_argument& error) {
    errors.push_back(std::format("invalid identity: {}", error.what()));
  }

  if (!errors.empty()) {
    return make_error(join_errors(errors));
  }

  return ConfigResult{.config = config, .message = {}, .help_requested = false};
}

} // namespace dauercollect::app
