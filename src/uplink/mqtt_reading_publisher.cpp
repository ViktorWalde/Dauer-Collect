/// Responsibility: Orchestrate the MQTT 3.1.1 QoS 1 publishing session by coordinating
/// wire-format encoding (`mqtt_codec`), bounded TCP transport (`tcp_transport`), and
/// exponential reconnect backoff (`reconnect_backoff`).
/// Role: orchestrator
/// Orchestrated by: app/collector, apps/dauercollect
/// Criticality: data, security, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section MQTT Contract

#include "dauercollect/uplink/mqtt_reading_publisher.hpp"

#include "dauercollect/domain/reading.hpp"
#include "dauercollect/serialization/reading_json.hpp"
#include "dauercollect/uplink/mqtt_codec.hpp"
#include "reconnect_backoff.hpp"
#include "tcp_transport.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>

namespace dauercollect::uplink {
namespace {

using Clock = detail::SteadyClock;

/// Upper bound on best-effort DISCONNECT flush during shutdown/destruction (N-09).
constexpr std::chrono::milliseconds max_disconnect_timeout{250};

/// Reads one bounded MQTT control packet: fixed header, remaining-length varint, and body.
[[nodiscard]] auto receive_packet(int descriptor, Clock::time_point deadline)
    -> std::optional<PacketBytes> {
  auto packet = detail::receive_exactly(descriptor, 1, deadline);

  if (!packet.has_value()) {
    return std::nullopt;
  }

  PacketBytes length_bytes;

  while (length_bytes.size() < 4) {
    auto next = detail::receive_exactly(descriptor, 1, deadline);

    if (!next.has_value()) {
      return std::nullopt;
    }

    length_bytes.push_back(next->front());

    if ((next->front() & 0x80U) == 0U) {
      break;
    }
  }

  const auto remaining = decode_remaining_length(length_bytes);

  // Enforce strict incoming packet cap *before* allocating the body (N-01 / RNF-51).
  if (!remaining.has_value() || remaining->value > detail::max_incoming_remaining_length) {
    return std::nullopt;
  }

  packet->insert(packet->end(), length_bytes.begin(), length_bytes.end());

  if (remaining->value > 0) {
    auto body = detail::receive_exactly(descriptor, remaining->value, deadline);

    if (!body.has_value()) {
      return std::nullopt;
    }

    packet->insert(packet->end(), body->begin(), body->end());
  }

  return packet;
}

[[nodiscard]] auto describe_return_code(ConnectReturnCode code) -> std::string_view {
  switch (code) {
  case ConnectReturnCode::Accepted:
    return "accepted";
  case ConnectReturnCode::UnacceptableProtocolVersion:
    return "unacceptable protocol version";
  case ConnectReturnCode::IdentifierRejected:
    return "client identifier rejected";
  case ConnectReturnCode::ServerUnavailable:
    return "broker unavailable";
  case ConnectReturnCode::BadCredentials:
    return "bad username or password";
  case ConnectReturnCode::NotAuthorized:
    return "not authorized";
  }

  return "unknown return code";
}

} // namespace

MqttReadingPublisher::MqttReadingPublisher(Options options) : options_{std::move(options)} {}

MqttReadingPublisher::~MqttReadingPublisher() {
  disconnect();
}

auto MqttReadingPublisher::is_connected() const noexcept -> bool {
  return descriptor_ >= 0;
}

auto MqttReadingPublisher::last_error() const -> const std::string& {
  return last_error_;
}

auto MqttReadingPublisher::candidate_deadline(Clock::time_point now,
                                              Clock::time_point global_deadline,
                                              std::size_t remaining_candidates) noexcept
    -> Clock::time_point {
  return detail::compute_candidate_deadline(now, global_deadline, remaining_candidates);
}

auto MqttReadingPublisher::fail(std::string reason) -> void {
  last_error_ = std::move(reason);

  if (descriptor_ >= 0) {
    ::close(descriptor_);
    descriptor_ = -1;
  }
}

auto MqttReadingPublisher::disconnect() noexcept -> void {
  if (descriptor_ < 0) {
    return;
  }

  // Best-effort DISCONNECT with a short cap so destruction cannot block for `operation_timeout`
  // when the socket send buffer is full (N-09).
  const auto timeout = std::min(options_.operation_timeout, max_disconnect_timeout);
  const auto packet = encode_disconnect();
  static_cast<void>(detail::send_all(descriptor_, packet, Clock::now() + timeout));

  ::close(descriptor_);
  descriptor_ = -1;
}

auto MqttReadingPublisher::next_packet_identifier() noexcept -> std::uint16_t {
  // Zero is reserved by MQTT 3.1.1; wrap from 65535 back to 1.
  packet_identifier_ =
      packet_identifier_ == 0xFFFFU ? 1U : static_cast<std::uint16_t>(packet_identifier_ + 1U);

  return packet_identifier_;
}

auto MqttReadingPublisher::open_connection() -> bool {
  const auto global_deadline = Clock::now() + options_.connect_timeout;
  const auto tcp_result = detail::connect_tcp(options_.host, options_.port, global_deadline);

  if (tcp_result.descriptor < 0) {
    fail(tcp_result.error);
    return false;
  }

  descriptor_ = tcp_result.descriptor;

  ConnectOptions connect_options;
  connect_options.client_id = options_.client_id;
  connect_options.keep_alive_seconds = options_.keep_alive_seconds;
  connect_options.username = options_.username;
  connect_options.password = options_.password;

  const auto connect_packet = encode_connect(connect_options);

  if (!detail::send_all(descriptor_, connect_packet, global_deadline)) {
    fail(std::format("sending CONNECT to {}:{} failed", options_.host, options_.port));
    return false;
  }

  const auto response = receive_packet(descriptor_, global_deadline);

  if (!response.has_value()) {
    fail(
        std::format("CONNACK from {}:{} timed out or was malformed", options_.host, options_.port));
    return false;
  }

  const auto return_code = decode_connack(*response);

  if (!return_code.has_value()) {
    fail("response to CONNECT is not a valid CONNACK");
    return false;
  }

  if (*return_code != ConnectReturnCode::Accepted) {
    fail(std::format("broker rejected connection: {}", describe_return_code(*return_code)));
    return false;
  }

  last_activity_ = Clock::now();
  last_error_.clear();
  return true;
}

auto MqttReadingPublisher::ensure_connected() -> bool {
  if (is_connected()) {
    return true;
  }

  if (consecutive_connect_failures_ > 0 && Clock::now() < next_connect_attempt_) {
    return false;
  }

  if (open_connection()) {
    consecutive_connect_failures_ = 0;
    next_connect_attempt_ = Clock::time_point{};
    return true;
  }

  ++consecutive_connect_failures_;
  const detail::ReconnectBackoffConfig backoff_config{
      .base_delay = options_.reconnect_base_delay,
      .max_delay = options_.reconnect_max_delay,
      .jitter_percent = options_.reconnect_jitter_percent,
  };
  next_connect_attempt_ =
      Clock::now() +
      detail::next_reconnect_delay(backoff_config, consecutive_connect_failures_, jitter_state_);
  return false;
}

auto MqttReadingPublisher::publish(const domain::Reading& reading) -> bool {
  try {
    if (!ensure_connected()) {
      return false;
    }

    const auto deadline = Clock::now() + options_.operation_timeout;
    const auto identifier = next_packet_identifier();
    const auto packet =
        encode_publish(reading.mqtt_topic(), serialization::to_mqtt_payload(reading), identifier);

    if (!detail::send_all(descriptor_, packet, deadline)) {
      fail(std::format("sending PUBLISH to {}:{} failed", options_.host, options_.port));
      return false;
    }

    const auto response = receive_packet(descriptor_, deadline);

    if (!response.has_value()) {
      fail("PUBACK timed out or was malformed");
      return false;
    }

    const auto acknowledged = decode_puback(*response);

    if (!acknowledged.has_value() || *acknowledged != identifier) {
      fail("PUBACK out of order or malformed");
      return false;
    }

    last_activity_ = Clock::now();
    last_error_.clear();
    return true;
  } catch (const std::exception& error) {
    // Network or codec errors must never terminate the collector; returning false keeps the
    // reading queued durably.
    fail(std::format("unexpected error while publishing: {}", error.what()));
    return false;
  }
}

auto MqttReadingPublisher::keep_alive() -> bool {
  try {
    if (!is_connected() || options_.keep_alive_seconds == 0) {
      return true;
    }

    // Half the advertised keep-alive interval in milliseconds (N-09) so `1s` yields 500ms.
    const auto interval = std::chrono::milliseconds{options_.keep_alive_seconds} * 500;

    if (Clock::now() - last_activity_ < interval) {
      return true;
    }

    const auto deadline = Clock::now() + options_.operation_timeout;
    const auto packet = encode_pingreq();

    if (!detail::send_all(descriptor_, packet, deadline)) {
      fail(std::format("sending PINGREQ to {}:{} failed", options_.host, options_.port));
      return false;
    }

    const auto response = receive_packet(descriptor_, deadline);

    if (!response.has_value() || !is_pingresp(*response)) {
      fail("PINGRESP timed out or was malformed");
      return false;
    }

    last_activity_ = Clock::now();
    last_error_.clear();
    return true;
  } catch (const std::exception& error) {
    fail(std::format("unexpected error during keep-alive: {}", error.what()));
    return false;
  }
}

} // namespace dauercollect::uplink
