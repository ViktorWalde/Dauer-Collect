#pragma once

/// Responsibility: Encode and decode the MQTT 3.1.1 publisher control packets (`CONNECT`,
/// `CONNACK`, QoS 1 `PUBLISH`, `PUBACK`, `PINGREQ`, `PINGRESP`, `DISCONNECT`) and variable-length
/// remaining-length varints strictly according to the protocol specification.
/// Role: specialist
/// Orchestrated by: uplink/mqtt_reading_publisher
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section MQTT Contract

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dauercollect::uplink {

/// Raw bytes of an MQTT control packet.
using PacketBytes = std::vector<std::uint8_t>;

/// MQTT 3.1.1 packet types used by a publisher.
///
/// A collector only publishes: it never subscribes to topics or receives application
/// messages. This narrows the required protocol subset to CONNECT/CONNACK, PUBLISH/PUBACK,
/// PINGREQ/PINGRESP, and DISCONNECT -- small enough to implement and test byte-by-byte,
/// avoiding pulling a full third-party MQTT library into the project.
enum class PacketType : std::uint8_t {
  Connect = 1,
  Connack = 2,
  Publish = 3,
  Puback = 4,
  Pingreq = 12,
  Pingresp = 13,
  Disconnect = 14,
};

/// CONNACK return codes per section 3.2.2.3 of the MQTT 3.1.1 specification.
enum class ConnectReturnCode : std::uint8_t {
  Accepted = 0,
  UnacceptableProtocolVersion = 1,
  IdentifierRejected = 2,
  ServerUnavailable = 3,
  BadCredentials = 4,
  NotAuthorized = 5,
};

/// Parameters for an MQTT CONNECT packet.
struct ConnectOptions final {
  /// Client identifier used by the broker to identify the session.
  std::string client_id;

  /// Seconds before the broker considers an idle client dead.
  std::uint16_t keep_alive_seconds{60};

  /// Clean session flag. Enabled by default: durability lives in our on-disk queue, not in
  /// broker session state. Relying on the broker to retain state would create a second
  /// source of truth for the very data the queue already guarantees.
  bool clean_session{true};

  std::string username;
  std::string password;
};

/// MQTT remaining-length varint: 7 data bits per byte, bit 8 as continuation flag.
///
/// Encodes up to 268,435,455 bytes in at most four bytes. Getting this encoding wrong is the
/// classic failure mode of hand-written MQTT clients that pass unit tests and break in the
/// field: small payloads fit in one byte and hide the bug until the first message over 127
/// bytes.
///
/// Throws `std::length_error` above the maximum: four bytes cannot represent the value, and
/// encoding it anyway would emit a varint no broker can decode.
[[nodiscard]] auto encode_remaining_length(std::size_t length) -> PacketBytes;

/// Result of decoding an MQTT remaining-length varint.
struct RemainingLength final {
  std::size_t value{0};

  /// Bytes consumed by the varint itself (1 to 4).
  std::size_t byte_count{0};
};

/// Decodes a remaining-length varint from the front of `bytes`.
///
/// Returns empty when more bytes are required to terminate the varint or when it exceeds
/// four bytes -- which the specification treats as a malformed packet, not a larger number.
[[nodiscard]] auto decode_remaining_length(std::span<const std::uint8_t> bytes) noexcept
    -> std::optional<RemainingLength>;

/// Encodes a CONNECT packet.
///
/// Throws `std::length_error` if client_id, username, or password exceeds 65,535 bytes, the
/// maximum representable by MQTT's 16-bit string length prefix.
[[nodiscard]] auto encode_connect(const ConnectOptions& options) -> PacketBytes;

/// Encodes a QoS 1 PUBLISH packet.
///
/// QoS 1 is the only level coherent with the rest of the design: QoS 0 provides no
/// acknowledgement for queue `ack`, while QoS 2 adds two network round-trips to eliminate
/// duplicates that the consumer already deduplicates via sequence numbers.
///
/// Throws `std::invalid_argument` if `topic` is empty or `packet_identifier == 0`, and
/// `std::length_error` if `topic` exceeds 65,535 bytes or the total packet exceeds the
/// remaining-length limit.
[[nodiscard]] auto encode_publish(std::string_view topic, std::string_view payload,
                                  std::uint16_t packet_identifier) -> PacketBytes;

[[nodiscard]] auto encode_pingreq() -> PacketBytes;
[[nodiscard]] auto encode_disconnect() -> PacketBytes;

/// Extracts the return code from a complete CONNACK packet, or empty if malformed.
[[nodiscard]] auto decode_connack(std::span<const std::uint8_t> packet) noexcept
    -> std::optional<ConnectReturnCode>;

/// Extracts the acknowledged packet identifier from a PUBACK packet, or empty if malformed.
[[nodiscard]] auto decode_puback(std::span<const std::uint8_t> packet) noexcept
    -> std::optional<std::uint16_t>;

/// Returns true when `packet` is a complete, valid PINGRESP.
///
/// Returns `bool` rather than `std::optional` because PINGRESP carries no payload: its sole
/// meaning is its arrival, confirming the connection is still alive.
[[nodiscard]] auto is_pingresp(std::span<const std::uint8_t> packet) noexcept -> bool;

} // namespace dauercollect::uplink
