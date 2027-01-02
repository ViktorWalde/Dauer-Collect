/// Responsibility: Encode and decode the MQTT 3.1.1 publisher control packets (`CONNECT`,
/// `CONNACK`, QoS 1 `PUBLISH`, `PUBACK`, `PINGREQ`, `PINGRESP`, `DISCONNECT`) and variable-length
/// remaining-length varints strictly according to the protocol specification.
/// Role: specialist
/// Orchestrated by: uplink/mqtt_reading_publisher
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section MQTT Contract

#include "dauercollect/uplink/mqtt_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

namespace dauercollect::uplink {
namespace {

/// Maximum bytes in a remaining-length varint (MQTT 3.1.1 section 2.2.3).
constexpr std::size_t max_remaining_length_bytes = 4;

constexpr std::uint8_t continuation_bit = 0x80U;
constexpr std::uint8_t varint_value_mask = 0x7FU;

/// Largest remaining length representable in a 4-byte varint (section 2.2.3).
constexpr std::size_t max_remaining_length = 268'435'455;

/// Largest UTF-8 string field representable with a 16-bit length prefix (section 1.5.3).
constexpr std::size_t max_string_length = 0xFFFF;

/// Fixed header byte: packet type in upper 4 bits, flags in lower 4 bits.
[[nodiscard]] constexpr auto fixed_header(PacketType type, std::uint8_t flags) noexcept
    -> std::uint8_t {
  return static_cast<std::uint8_t>((static_cast<std::uint8_t>(type) << 4U) | flags);
}

/// MQTT length-prefixed string field: 2-byte big-endian length followed by raw bytes.
/// Shared format for topics, client identifiers, and credentials.
auto append_string(PacketBytes& packet, std::string_view value) -> void {
  // Without this check, the `static_cast` below silently truncated the length: a 65,536-byte
  // topic was declared with length 0 and the broker parsed the topic itself as the rest of
  // the packet. Found by the `mqtt_codec` fuzz target. The caller (`publish`) translates the
  // exception into a delivery failure per the port contract.
  if (value.size() > max_string_length) {
    throw std::length_error{
        std::format("MQTT field of {} bytes exceeds limit of {}", value.size(), max_string_length)};
  }

  const auto length = static_cast<std::uint16_t>(value.size());
  packet.push_back(static_cast<std::uint8_t>(length >> 8U));
  packet.push_back(static_cast<std::uint8_t>(length & 0xFFU));

  for (const char character : value) {
    packet.push_back(static_cast<std::uint8_t>(character));
  }
}

/// Combines fixed header, remaining-length varint, and body into a socket-ready packet.
[[nodiscard]] auto assemble(std::uint8_t header, const PacketBytes& body) -> PacketBytes {
  PacketBytes packet;
  packet.push_back(header);

  const auto length = encode_remaining_length(body.size());
  packet.insert(packet.end(), length.begin(), length.end());
  packet.insert(packet.end(), body.begin(), body.end());

  return packet;
}

/// Verifies fixed header and remaining length for a short fixed-size packet.
[[nodiscard]] auto is_expected_packet(std::span<const std::uint8_t> packet, PacketType type,
                                      std::size_t expected_size) noexcept -> bool {
  if (packet.size() != expected_size) {
    return false;
  }

  // MQTT-2.2.2-1 requires reserved flags `0000` on CONNACK, PUBACK, and PINGRESP (N-09).
  return packet[0] == fixed_header(type, 0U) &&
         packet[1] == static_cast<std::uint8_t>(expected_size - 2);
}

} // namespace

auto encode_remaining_length(std::size_t length) -> PacketBytes {
  // The loop below stops at four bytes. Above the maximum, the fourth byte would retain the
  // continuation bit with a truncated value -- a varint no decoder accepts.
  if (length > max_remaining_length) {
    throw std::length_error{
        std::format("remaining length {} exceeds limit of {}", length, max_remaining_length)};
  }

  PacketBytes encoded;

  // Always emits at least one byte, including for zero length: PINGREQ and DISCONNECT have
  // empty bodies and require an explicit 0x00 byte, otherwise the broker would parse the
  // start of the next packet as this packet's length.
  for (std::size_t index = 0; index < max_remaining_length_bytes; ++index) {
    auto byte = static_cast<std::uint8_t>(length % 128U);
    length /= 128U;

    if (length > 0) {
      byte = static_cast<std::uint8_t>(byte | continuation_bit);
    }

    encoded.push_back(byte);

    if (length == 0) {
      break;
    }
  }

  return encoded;
}

auto decode_remaining_length(std::span<const std::uint8_t> bytes) noexcept
    -> std::optional<RemainingLength> {
  std::size_t value = 0;
  std::size_t multiplier = 1;

  for (std::size_t index = 0; index < bytes.size() && index < max_remaining_length_bytes; ++index) {
    const std::uint8_t byte = bytes[index];
    value += static_cast<std::size_t>(byte & varint_value_mask) * multiplier;

    if ((byte & continuation_bit) == 0U) {
      return RemainingLength{.value = value, .byte_count = index + 1};
    }

    multiplier *= 128U;
  }

  return std::nullopt;
}

auto encode_connect(const ConnectOptions& options) -> PacketBytes {
  PacketBytes body;

  append_string(body, "MQTT");
  body.push_back(4U); // protocol level: 4 == MQTT 3.1.1

  std::uint8_t flags = 0;

  if (options.clean_session) {
    flags = static_cast<std::uint8_t>(flags | 0x02U);
  }

  if (!options.username.empty()) {
    flags = static_cast<std::uint8_t>(flags | 0x80U);
  }

  // Password may only be sent alongside a username per section 3.1.2.9. Sending a password
  // without a username is malformed and causes the broker to drop the connection silently.
  if (!options.username.empty() && !options.password.empty()) {
    flags = static_cast<std::uint8_t>(flags | 0x40U);
  }

  body.push_back(flags);
  body.push_back(static_cast<std::uint8_t>(options.keep_alive_seconds >> 8U));
  body.push_back(static_cast<std::uint8_t>(options.keep_alive_seconds & 0xFFU));

  append_string(body, options.client_id);

  if (!options.username.empty()) {
    append_string(body, options.username);

    if (!options.password.empty()) {
      append_string(body, options.password);
    }
  }

  return assemble(fixed_header(PacketType::Connect, 0U), body);
}

auto encode_publish(std::string_view topic, std::string_view payload,
                    std::uint16_t packet_identifier) -> PacketBytes {
  // MQTT-3.3.2-1 requires a non-empty topic name; MQTT-2.3.1-1 requires a non-zero packet
  // identifier for QoS > 0 (N-09).
  if (topic.empty()) {
    throw std::invalid_argument{"MQTT PUBLISH topic must not be empty"};
  }

  if (packet_identifier == 0U) {
    throw std::invalid_argument{"MQTT packet identifier must not be zero for QoS 1"};
  }

  PacketBytes body;
  append_string(body, topic);

  // Packet identifier is present only for QoS > 0; PUBACK echoes it to identify which
  // message was acknowledged.
  body.push_back(static_cast<std::uint8_t>(packet_identifier >> 8U));
  body.push_back(static_cast<std::uint8_t>(packet_identifier & 0xFFU));

  for (const char character : payload) {
    body.push_back(static_cast<std::uint8_t>(character));
  }

  // Flags 0x02 == QoS 1, DUP=0, RETAIN=0. Enabling RETAIN would make the broker cache the
  // last reading and deliver stale telemetry to every new subscriber as if it were live.
  return assemble(fixed_header(PacketType::Publish, 0x02U), body);
}

auto encode_pingreq() -> PacketBytes {
  return assemble(fixed_header(PacketType::Pingreq, 0U), {});
}

auto encode_disconnect() -> PacketBytes {
  return assemble(fixed_header(PacketType::Disconnect, 0U), {});
}

auto decode_connack(std::span<const std::uint8_t> packet) noexcept
    -> std::optional<ConnectReturnCode> {
  if (!is_expected_packet(packet, PacketType::Connack, 4)) {
    return std::nullopt;
  }

  // MQTT-3.2.2.2: bits 7..1 of Connect Acknowledge Flags are reserved and must be zero, and
  // with `clean_session=1` Session Present (bit 0) must also be zero (N-09).
  if (packet[2] != 0x00U) {
    return std::nullopt;
  }

  if (packet[3] > static_cast<std::uint8_t>(ConnectReturnCode::NotAuthorized)) {
    return std::nullopt;
  }

  return static_cast<ConnectReturnCode>(packet[3]);
}

auto decode_puback(std::span<const std::uint8_t> packet) noexcept -> std::optional<std::uint16_t> {
  if (!is_expected_packet(packet, PacketType::Puback, 4)) {
    return std::nullopt;
  }

  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(packet[2]) << 8U) | packet[3]);
}

auto is_pingresp(std::span<const std::uint8_t> packet) noexcept -> bool {
  return is_expected_packet(packet, PacketType::Pingresp, 2);
}

} // namespace dauercollect::uplink
