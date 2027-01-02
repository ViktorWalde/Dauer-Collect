#pragma once

/// Responsibility: Orchestrate the MQTT 3.1.1 QoS 1 publishing session by coordinating
/// wire-format encoding (`mqtt_codec`), bounded TCP transport (`tcp_transport`), and
/// exponential reconnect backoff (`reconnect_backoff`).
/// Role: orchestrator
/// Orchestrated by: app/collector, apps/dauercollect
/// Criticality: data, security, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section MQTT Contract

#include "dauercollect/domain/reading.hpp"
#include "dauercollect/uplink/reading_publisher.hpp"

#include <chrono>
#include <cstdint>
#include <string>

namespace dauercollect::uplink {

/// MQTT 3.1.1 publisher over TCP, built directly on this project's codec.
///
/// The governing rule of the class: **`publish` never throws**. The port promises to return
/// `false` on delivery failure, and the collector relies on that to turn broker outages into
/// queue backlog growth. Letting an exception escape here would terminate the process in the
/// exact scenario the project exists to survive -- unreliable field connectivity.
///
/// Connections are lazy and self-healing: `publish` connects on demand, and any socket error
/// marks the connection dead so the next attempt reconnects instead of reusing a broken
/// descriptor.
class MqttReadingPublisher final : public ReadingPublisher {
public:
  struct Options final {
    std::string host{"127.0.0.1"};
    std::uint16_t port{1883};

    /// Client identifier. Should remain stable across restarts of the same collector.
    std::string client_id{"dauercollect"};

    std::string username;
    std::string password;

    std::uint16_t keep_alive_seconds{60};

    /// Deadline for establishing TCP connectivity and receiving CONNACK.
    std::chrono::milliseconds connect_timeout{std::chrono::seconds{5}};

    /// Deadline for receiving PUBACK for a published message.
    ///
    /// Needed because an overloaded broker does not close the TCP connection -- it simply
    /// stops responding. Without a deadline, the collector would block in `read` forever and
    /// stop collecting, trading a visible outage for a hung process.
    std::chrono::milliseconds operation_timeout{std::chrono::seconds{5}};

    /// Initial reconnect delay after failure (exponential backoff, RF-22 / N-08).
    /// Zero disables backoff (useful in tests that require immediate reconnection).
    std::chrono::milliseconds reconnect_base_delay{std::chrono::milliseconds{250}};

    /// Upper cap on reconnect delay between consecutive failed attempts.
    std::chrono::milliseconds reconnect_max_delay{std::chrono::seconds{30}};

    /// Jitter range (0..100%) randomly subtracted from computed backoff to avoid
    /// thundering-herd reconnects across multiple machines sharing one broker.
    std::uint8_t reconnect_jitter_percent{20};
  };

  explicit MqttReadingPublisher(Options options);

  MqttReadingPublisher(const MqttReadingPublisher&) = delete;
  MqttReadingPublisher(MqttReadingPublisher&&) = delete;
  auto operator=(const MqttReadingPublisher&) -> MqttReadingPublisher& = delete;
  auto operator=(MqttReadingPublisher&&) -> MqttReadingPublisher& = delete;
  ~MqttReadingPublisher() override;

  /// Publishes with QoS 1 and returns `true` only after receiving the matching PUBACK.
  [[nodiscard]] auto publish(const domain::Reading& reading) -> bool override;

  /// Keeps the MQTT session alive when there is nothing to publish.
  ///
  /// CONNECT advertises `keep_alive_seconds` to the broker, and section 3.1.2.10 of the
  /// MQTT 3.1.1 specification requires the *client* to send a PINGREQ within that window or
  /// the broker drops the connection. A collector whose only traffic is telemetry hits this
  /// whenever the bus goes quiet (engine off, key out), so restarting the engine would find
  /// the connection already dead and log a spurious "uplink unavailable" warning.
  ///
  /// Never throws, for the same reason as `publish`: called from the main loop where an
  /// exception would crash the collector. Failure simply closes the socket so the next
  /// publish reconnects.
  ///
  /// Returns `false` only when a ping was actually attempted and failed. When disconnected,
  /// keep-alive is disabled (`0`), or the interval has not elapsed, nothing is sent and it
  /// returns `true`.
  [[nodiscard]] auto keep_alive() -> bool;

  [[nodiscard]] auto is_connected() const noexcept -> bool;

  /// Closes the session gracefully (best-effort DISCONNECT) and closes the socket.
  auto disconnect() noexcept -> void;

  /// Last observed error message for logging; empty while healthy.
  [[nodiscard]] auto last_error() const -> const std::string&;

  /// Computes the per-candidate TCP connect deadline within the global budget (N-04).
  [[nodiscard]] static auto
  candidate_deadline(std::chrono::steady_clock::time_point now,
                     std::chrono::steady_clock::time_point global_deadline,
                     std::size_t remaining_candidates) noexcept
      -> std::chrono::steady_clock::time_point;

private:
  [[nodiscard]] auto ensure_connected() -> bool;
  [[nodiscard]] auto open_connection() -> bool;
  [[nodiscard]] auto next_packet_identifier() noexcept -> std::uint16_t;
  auto fail(std::string reason) -> void;

  Options options_;
  int descriptor_{-1};
  std::uint16_t packet_identifier_{0};
  std::string last_error_;

  /// Last monotonic instant when traffic was sent on this connection.
  ///
  /// `steady_clock` rather than `system_clock`: wall-clock jumps (NTP, timezone) must not
  /// trigger premature pings or, worse, delay pings past the broker's keep-alive deadline.
  std::chrono::steady_clock::time_point last_activity_;

  /// Exponential reconnect backoff state (N-08 / RF-22).
  std::size_t consecutive_connect_failures_{0};
  std::chrono::steady_clock::time_point next_connect_attempt_;
  std::uint64_t jitter_state_{0x9E3779B97F4A7C15ULL};
};

} // namespace dauercollect::uplink
