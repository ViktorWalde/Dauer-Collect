#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/app/collector.hpp"
#include "dauercollect/app/config.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/queue/in_memory_reading_queue.hpp"
#include "dauercollect/uplink/reading_publisher.hpp"
#include "support/reading_fixtures.hpp"
#include "support/test_harness.hpp"

#include <chrono>
#include <cstddef>
#include <deque>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

using dauercollect::app::Collector;
using dauercollect::domain::Reading;
using dauercollect::testing::sample_reading;
using dauercollect::testing::TestRunner;

namespace {

/// Test-controlled source: yields exactly the scripted readings, then nothing.
class ScriptedSource final : public dauercollect::acquisition::ReadingSource {
public:
  auto add(Reading reading) -> void { queued_.push_back(std::move(reading)); }

  [[nodiscard]] auto next_reading() -> std::optional<Reading> override {
    if (queued_.empty()) {
      return std::nullopt;
    }

    auto reading = queued_.front();
    queued_.pop_front();
    return reading;
  }

private:
  std::deque<Reading> queued_;
};

/// Test-controlled publisher that toggles online/offline and records accepted readings.
///
/// This double makes the central failure scenario testable without a network: "broker
/// offline" becomes a single line of test setup instead of manually stopping a broker.
class ControllablePublisher final : public dauercollect::uplink::ReadingPublisher {
public:
  auto set_online(bool online) noexcept -> void { online_ = online; }

  [[nodiscard]] auto publish(const Reading& reading) -> bool override {
    ++attempts_;

    if (!online_) {
      return false;
    }

    accepted_.push_back(reading);
    return true;
  }

  [[nodiscard]] auto accepted() const -> const std::vector<Reading>& { return accepted_; }
  [[nodiscard]] auto attempts() const noexcept -> std::size_t { return attempts_; }

private:
  bool online_{true};
  std::size_t attempts_{0};
  std::vector<Reading> accepted_;
};

auto cycle_moves_readings_from_source_to_broker(TestRunner& runner) -> void {
  ScriptedSource source;
  dauercollect::queue::InMemoryReadingQueue queue;
  ControllablePublisher publisher;
  Collector collector{source, queue, publisher};

  source.add(sample_reading(1));
  source.add(sample_reading(2));

  const auto report = collector.run_cycle(10);

  runner.expect(report.collected == 2, "cycle must collect everything available from the source");
  runner.expect(report.published == 2, "cycle must publish everything collected");
  runner.expect(report.backlog == 0, "queue must end empty when uplink is online");
  runner.expect(!report.uplink_failed, "healthy uplink must not be reported as failed");
  runner.expect(publisher.accepted().size() == 2, "broker must have received both readings");
}

auto nothing_is_acknowledged_before_the_broker_confirms(TestRunner& runner) -> void {
  ScriptedSource source;
  dauercollect::queue::InMemoryReadingQueue queue;
  ControllablePublisher publisher;
  Collector collector{source, queue, publisher};

  publisher.set_online(false);
  source.add(sample_reading(1));
  source.add(sample_reading(2));

  const auto report = collector.run_cycle(10);

  // Core project invariant: an offline broker grows the queue, never drops readings, and
  // never crashes the process.
  runner.expect(report.collected == 2, "collection must not depend on uplink availability");
  runner.expect(report.published == 0, "nothing can be published while the broker is offline");
  runner.expect(report.uplink_failed, "uplink failure must be reported");
  runner.expect(report.backlog == 2, "readings must remain pending in the queue");
  runner.expect(queue.peek() == sample_reading(1), "oldest reading must remain at the front");
}

auto a_failed_publish_stops_the_cycle_instead_of_skipping_ahead(TestRunner& runner) -> void {
  ScriptedSource source;
  dauercollect::queue::InMemoryReadingQueue queue;
  ControllablePublisher publisher;
  Collector collector{source, queue, publisher};

  publisher.set_online(false);

  for (Reading::Sequence sequence = 1; sequence <= 5; ++sequence) {
    source.add(sample_reading(sequence));
  }

  const auto report = collector.run_cycle(10);

  // One attempt, not five. Retrying the entire queue every cycle while the broker is down
  // would burn one network timeout per reading and stall acquisition.
  runner.expect(publisher.attempts() == 1, "failure must stop flushing after one attempt");
  runner.expect(report.backlog == 5, "all readings must remain pending");
}

auto the_backlog_drains_in_order_when_the_broker_returns(TestRunner& runner) -> void {
  ScriptedSource source;
  dauercollect::queue::InMemoryReadingQueue queue;
  ControllablePublisher publisher;
  Collector collector{source, queue, publisher};

  publisher.set_online(false);

  for (Reading::Sequence sequence = 1; sequence <= 4; ++sequence) {
    source.add(sample_reading(sequence));
  }

  static_cast<void>(collector.run_cycle(10));

  publisher.set_online(true);
  const auto recovery = collector.run_cycle(10);

  runner.expect(recovery.published == 4, "entire backlog must drain once connectivity returns");
  runner.expect(recovery.backlog == 0, "queue must end empty after recovery");

  const auto& accepted = publisher.accepted();
  bool in_order = accepted.size() == 4;

  for (std::size_t index = 0; in_order && index < accepted.size(); ++index) {
    in_order = accepted[index].sequence() == index + 1;
  }

  runner.expect(in_order, "per-equipment order must be preserved on recovery");
}

auto the_per_cycle_ceiling_is_respected(TestRunner& runner) -> void {
  ScriptedSource source;
  dauercollect::queue::InMemoryReadingQueue queue;
  ControllablePublisher publisher;
  Collector collector{source, queue, publisher};

  for (Reading::Sequence sequence = 1; sequence <= 10; ++sequence) {
    source.add(sample_reading(sequence));
  }

  // Without a cap, an always-ready source would pin the cycle and starve publishing.
  const auto report = collector.run_cycle(3);

  runner.expect(report.collected == 3, "collection must stop at the per-cycle limit");
  runner.expect(report.published == 3, "publication must stop at the same limit");
}

auto config_defaults_produce_a_usable_collector(TestRunner& runner) -> void {
  const auto parsed = dauercollect::app::parse_config({});

  runner.expect(parsed.config.has_value(), "no arguments must yield a valid configuration");

  if (!parsed.config.has_value()) {
    return;
  }

  const auto& config = parsed.config.value();

  runner.expect(config.source == dauercollect::app::SourceKind::Simulated,
                "default source must be simulated so it runs without hardware");
  runner.expect(config.broker_port == 1883, "default port must be standard MQTT 1883");
  runner.expect(config.sync_on_write, "durability must be enabled by default");
}

auto config_reads_every_option(TestRunner& runner) -> void {
  const std::vector<std::string_view> arguments{"--source",
                                                "socketcan",
                                                "--can-interface",
                                                "can1",
                                                "--fleet",
                                                "fazenda-sul",
                                                "--equipment",
                                                "trator-07",
                                                "--journal",
                                                "/tmp/x.journal",
                                                "--broker-host",
                                                "broker.local",
                                                "--broker-port",
                                                "8883",
                                                "--client-id",
                                                "collector-7",
                                                "--username",
                                                "u",
                                                "--password",
                                                "p",
                                                "--cycle-interval-ms",
                                                "50",
                                                "--max-readings",
                                                "16",
                                                "--max-cycles",
                                                "3",
                                                "--no-sync",
                                                "--debug"};

  const auto parsed = dauercollect::app::parse_config(arguments);

  runner.expect(parsed.config.has_value(), "full command line must be accepted");

  if (!parsed.config.has_value()) {
    return;
  }

  const auto& config = parsed.config.value();

  runner.expect(config.source == dauercollect::app::SourceKind::SocketCan, "source must be parsed");
  runner.expect(config.can_interface == "can1", "CAN interface must be parsed");
  runner.expect(config.fleet == "fazenda-sul" && config.equipment == "trator-07",
                "identity must be parsed");
  runner.expect(config.journal_path == "/tmp/x.journal", "journal path must be parsed");
  runner.expect(config.broker_host == "broker.local" && config.broker_port == 8883,
                "broker endpoint must be parsed");
  runner.expect(config.client_id == "collector-7" && config.username == "u" &&
                    config.password == "p",
                "credentials must be parsed");
  runner.expect(config.cycle_interval == std::chrono::milliseconds{50}, "pacing must be parsed");
  runner.expect(config.max_readings_per_cycle == 16 && config.max_cycles == 3,
                "caps must be parsed");
  runner.expect(!config.sync_on_write && config.debug, "boolean flags must be parsed");
}

auto config_refuses_what_it_cannot_honour(TestRunner& runner) -> void {
  using dauercollect::app::parse_config;

  const std::vector<std::vector<std::string_view>> invalid{
      {"--non-existent-option"},
      {"--broker-port"},
      {"--broker-port", "0"},
      {"--broker-port", "70000"},
      {"--broker-port", "not-a-number"},
      {"--broker-host", ""},
      {"--journal", ""},
      {"--can-interface", ""},
      {"--can-interface", "overlong_interface_name_xx"},
      {"--password", "secret-without-user"},
      {"--fleet", "invalid/fleet"},
      {"--equipment", "equipment#1"},
      {"--source", "unknown-source"},
      {"--max-readings", "0"},
      {"--cycle-interval-ms", "-1"},
  };

  for (const auto& arguments : invalid) {
    const auto parsed = parse_config(arguments);

    runner.expect(!parsed.config.has_value() && !parsed.message.empty(),
                  "invalid argument must return an error message, not a silent fallback");
  }

  const auto help = parse_config(std::vector<std::string_view>{"--help"});
  runner.expect(help.help_requested && !help.config.has_value(),
                "--help must request usage text instead of starting the collector");
}

auto config_names_the_right_problem(TestRunner& runner) -> void {
  using dauercollect::app::parse_config;

  // Both errors look similar on the command line but mean different things to the operator.
  // Mixing them up tells a user with a typo to provide a missing value instead of fixing the
  // misspelled flag -- which happens if the missing-value check precedes option recognition.
  const auto typo = parse_config(std::vector<std::string_view>{"--flet"});
  runner.expect(typo.message.contains("unknown option"),
                "unknown flag at end of line must be reported as unknown option");

  const auto missing = parse_config(std::vector<std::string_view>{"--fleet"});
  runner.expect(missing.message.contains("requires a value"),
                "valid flag without value must be reported as missing value");
}

// RF-34 / N-09 / D-14: full startup validation reports all errors at once.
auto config_reports_all_errors_at_once(TestRunner& runner) -> void {
  using dauercollect::app::parse_config;

  const std::vector<std::string_view> multiple_errors{"--broker-port", "0", "--journal",  "",
                                                      "--broker-host", "",  "--password", "secret"};
  const auto parsed = parse_config(multiple_errors);

  runner.expect(!parsed.config.has_value(), "configuration with multiple errors must be rejected");
  runner.expect(parsed.message.contains("invalid port"), "must report port 0");
  runner.expect(parsed.message.contains("--journal"), "must report empty journal");
  runner.expect(parsed.message.contains("--broker-host"), "must report empty host");
  runner.expect(parsed.message.contains("--password"), "must report password without username");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("cycle moves readings from source to broker",
             cycle_moves_readings_from_source_to_broker);
  runner.run("nothing is acknowledged before broker confirms",
             nothing_is_acknowledged_before_the_broker_confirms);
  runner.run("failed publish stops cycle instead of skipping ahead",
             a_failed_publish_stops_the_cycle_instead_of_skipping_ahead);
  runner.run("backlog drains in order when broker returns",
             the_backlog_drains_in_order_when_the_broker_returns);
  runner.run("per-cycle ceiling is respected", the_per_cycle_ceiling_is_respected);
  runner.run("config defaults produce a usable collector",
             config_defaults_produce_a_usable_collector);
  runner.run("config parses every option", config_reads_every_option);
  runner.run("config rejects invalid arguments", config_refuses_what_it_cannot_honour);
  runner.run("config names the right CLI error", config_names_the_right_problem);
  runner.run("config reports all errors at once (RF-34 / N-09)", config_reports_all_errors_at_once);

  return runner.report();
}
