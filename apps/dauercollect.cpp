/// Responsibility: Assemble concrete acquisition, durable queue, and MQTT uplink adapters
/// from parsed CLI configuration, run the collector main loop with signal-driven graceful
/// shutdown, and map fatal startup errors to exit codes.
/// Role: composition root
/// Orchestrated by: process entry point
/// Criticality: availability [provisional]
/// Documented in: docs/engineering/08-responsibilities.md, section 2.6

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/acquisition/simulated_reading_source.hpp"
#include "dauercollect/app/collector.hpp"
#include "dauercollect/app/config.hpp"
#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"
#include "dauercollect/platform/logging.hpp"
#include "dauercollect/platform/signal_handling.hpp"
#include "dauercollect/queue/journal_reading_queue.hpp"
#include "dauercollect/uplink/mqtt_reading_publisher.hpp"

#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <format>
#include <iostream>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

#ifdef __linux__
#include "dauercollect/acquisition/socketcan_reading_source.hpp"
#endif

namespace {

using dauercollect::acquisition::CanFrame;
using dauercollect::acquisition::ReadingSource;
using dauercollect::acquisition::SimulatedReadingSource;
using dauercollect::app::Collector;
using dauercollect::app::Config;
using dauercollect::app::SourceKind;
using dauercollect::domain::Equipment;
using dauercollect::domain::SequenceGenerator;
using dauercollect::queue::JournalReadingQueue;
using dauercollect::uplink::MqttReadingPublisher;

namespace platform = dauercollect::platform;

/// Plausible J1939 frames for a running engine, used by the simulated source.
///
/// Values are chosen to be immediately recognizable when inspecting the broker: 1500 rpm,
/// 85 C coolant temperature, 20 L/h fuel rate, and 75% fuel level. A simulator emitting
/// zeros would pass the same checks while demonstrating nothing.
[[nodiscard]] auto demonstration_frames() -> std::vector<CanFrame> {
  return {
      // EEC1 (61444): 25% torque, 1500 rpm engine speed (12000 * 0.125).
      CanFrame{.identifier = 0x0CF00400U,
               .data = {0xFF, 0x7D, 0x96, 0xE0, 0x2E, 0x00, 0xFF, 0xFF},
               .length = 8},
      // ET1 (65262): 85 C coolant (125 - 40), 40 C fuel temperature.
      CanFrame{.identifier = 0x18FEEE00U,
               .data = {0x7D, 0x50, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
               .length = 8},
      // LFE (65266): 20 L/h fuel rate (400 * 0.05).
      CanFrame{.identifier = 0x18FEF200U,
               .data = {0x90, 0x01, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
               .length = 8},
      // DD (65276): 75% fuel level (187 * 0.4).
      CanFrame{.identifier = 0x18FEFC00U,
               .data = {0xFF, 0xBB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
               .length = 8},
  };
}

/// Source chosen by configuration, paired with the sequence generator it owns.
///
/// The generator travels alongside because it must be re-seeded from durable queue
/// watermarks, and the `ReadingSource` port deliberately does not expose that detail.
struct SelectedSource final {
  std::unique_ptr<ReadingSource> source;
  SequenceGenerator* sequences{nullptr};
};

[[nodiscard]] auto make_source(const Config& config, const Equipment& equipment) -> SelectedSource {
  if (config.source == SourceKind::SocketCan) {
#ifdef __linux__
    dauercollect::acquisition::SocketCanReadingSource::Options options{
        .interface_name = config.can_interface,
        .equipment = equipment,
        .frames_per_batch = config.max_readings_per_cycle};
    auto source =
        std::make_unique<dauercollect::acquisition::SocketCanReadingSource>(std::move(options));
    auto* const sequences = &source->sequences();

    return SelectedSource{.source = std::move(source), .sequences = sequences};
#else
    throw std::runtime_error{"socketcan source unavailable: built without Linux support"};
#endif
  }

  SimulatedReadingSource::Options options{.equipment = equipment,
                                          .frames = demonstration_frames(),
                                          .start = std::chrono::system_clock::now(),
                                          .step = std::chrono::milliseconds{100},
                                          .repeat = true,
                                          .paced = true};
  auto source = std::make_unique<SimulatedReadingSource>(std::move(options));
  auto* const sequences = &source->sequences();

  return SelectedSource{.source = std::move(source), .sequences = sequences};
}

/// Continues sequence numbering from where the previous process stopped.
///
/// Uses the per-equipment watermarks persisted by the journal (`last_sequences`) rather than
/// only pending readings: even after draining and compacting the entire queue, sequence
/// numbers keep advancing without resetting to 1 (D-01).
auto restore_sequences(const JournalReadingQueue& queue, SequenceGenerator& sequences) -> void {
  for (const auto& [equipment, sequence] : queue.last_sequences()) {
    sequences.observe(equipment, sequence);
  }
}

[[nodiscard]] auto run(const Config& config) -> int {
  platform::set_debug_enabled(config.debug);
  platform::install_shutdown_handlers();

  const Equipment equipment{config.fleet, config.equipment};

  JournalReadingQueue queue{JournalReadingQueue::Options{
      .path = config.journal_path,
      .compaction_threshold = JournalReadingQueue::Options{}.compaction_threshold,
      .sync_on_write = config.sync_on_write}};

  if (queue.discarded_on_open() > 0) {
    platform::log_warning(
        std::format("journal had {} invalid trailing byte(s) discarded on open: interrupted write",
                    queue.discarded_on_open()));
  }

  auto selected = make_source(config, equipment);
  restore_sequences(queue, *selected.sequences);

  MqttReadingPublisher publisher{MqttReadingPublisher::Options{.host = config.broker_host,
                                                               .port = config.broker_port,
                                                               .client_id = config.client_id,
                                                               .username = config.username,
                                                               .password = config.password}};

  Collector collector{*selected.source, queue, publisher};

  platform::log_info(std::format("dauercollect started: equipment={} journal={} broker={}:{} "
                                 "recovered-pending={}",
                                 equipment.topic_name(), config.journal_path.string(),
                                 config.broker_host, config.broker_port, queue.depth()));

  bool uplink_was_down = false;

  for (std::size_t cycle = 0; !platform::shutdown_requested(); ++cycle) {
    if (config.max_cycles > 0 && cycle >= config.max_cycles) {
      break;
    }

    const auto report = collector.run_cycle(config.max_readings_per_cycle);

    // Log on state transitions, not every cycle. Warning every 200 ms while the broker is
    // down would flood journald in minutes and bury the moment connectivity returned, which
    // is the one event operators actually look for later.
    if (report.uplink_failed && !uplink_was_down) {
      platform::log_warning(std::format("uplink unavailable ({}); queue growing, backlog={}",
                                        publisher.last_error(), report.backlog));
      uplink_was_down = true;
    } else if (!report.uplink_failed && uplink_was_down) {
      platform::log_info(std::format("uplink restored; backlog={}", report.backlog));
      uplink_was_down = false;
    }

    platform::log_debug(std::format("cycle={} collected={} published={} backlog={}", cycle,
                                    report.collected, report.published, report.backlog));

    // Sleep only when the cycle did no work and the source has drained its socket. If the
    // socket still has pending frames (e.g., burst of ignored frames or batch limit hit),
    // sleeping 200 ms would risk silent kernel receive-buffer drops (N-03).
    if (report.collected == 0 && report.published == 0 && !selected.source->has_pending_data()) {
      // Idle cycles are precisely when the broker stops seeing traffic and starts counting
      // keep-alive. Ping here before sleeping so bus silence does not drop the connection --
      // `keep_alive()` only transmits near the deadline, so short idle cycles cost nothing.
      if (!publisher.keep_alive()) {
        platform::log_debug(std::format("keep-alive failed ({}); next publish will reconnect",
                                        publisher.last_error()));
      }

      std::this_thread::sleep_for(config.cycle_interval);
    }
  }

  publisher.disconnect();
  platform::log_info(std::format("dauercollect stopped; preserved backlog={}", queue.depth()));

  return EXIT_SUCCESS;
}

} // namespace

auto main(int argc, char** argv) -> int {
  // `argv` is a raw C array. Converting it to a `span` once isolates pointer arithmetic to
  // the program boundary; from `parse_config` inward only named string views exist. The
  // `argc > 1 && argv != nullptr` guard avoids UB if invoked with `argc == 0` via `execve`
  // (N-09).
  std::vector<std::string_view> arguments;

  if (argc > 1 && argv != nullptr) {
    const auto raw_arguments = std::span{argv, static_cast<std::size_t>(argc)}.subspan(1);
    arguments.assign(raw_arguments.begin(), raw_arguments.end());
  }

  const auto parsed = dauercollect::app::parse_config(arguments);

  if (parsed.help_requested) {
    std::cout << parsed.message;
    return EXIT_SUCCESS;
  }

  if (!parsed.config.has_value()) {
    std::cerr << parsed.message << "\n\n" << dauercollect::app::usage_text();
    return EXIT_FAILURE;
  }

  try {
    return run(*parsed.config);
  } catch (const std::exception& error) {
    // Startup failures (invalid identity, inaccessible journal, missing CAN interface) exit
    // with a clear error message instead of `std::terminate`. Under systemd, this becomes a
    // readable journal line and triggers `Restart=on-failure`.
    platform::log_error(std::format("fatal error: {}", error.what()));
    return EXIT_FAILURE;
  }
}
