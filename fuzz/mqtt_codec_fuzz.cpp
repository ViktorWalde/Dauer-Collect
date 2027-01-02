// Target: MQTT 3.1.1 codec (`mqtt_codec.hpp`).
//
// Two halves. Decoders consume broker bytes arriving over the network, which are untrusted
// input; encoders consume data from our own collector, where the hazard is emitting a packet
// whose length fields disagree with its contents. The broker would parse the remainder of
// the stream out of alignment, surfacing only as an unexplained disconnect.
//
// Properties:
//   1. decoders never read out of bounds and only accept the exact specification shape;
//   2. remaining length: decode(encode(n)) == n across the protocol range, and values above
//      the maximum are rejected rather than misencoded;
//   3. encoded PUBLISH and CONNECT packets are self-consistent: every length prefix matches
//      its body, or encoding throws `std::length_error`.

#include "dauercollect/uplink/mqtt_codec.hpp"
#include "support/fuzz_input.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;
using dauercollect::fuzzing::require_value;
namespace mqtt = dauercollect::uplink;

namespace {

constexpr std::size_t max_remaining_length = 268'435'455; // 0xFF,0xFF,0xFF,0x7F
constexpr std::size_t max_string_length = 0xFFFF;
/// Ceiling for generated strings: slightly past the 16-bit limit to exercise rejection.
constexpr std::size_t generated_string_ceiling = max_string_length + 4096;

/// Sequential reader over an already-encoded packet to verify every field in order.
class PacketWalker final {
public:
  explicit PacketWalker(std::span<const std::uint8_t> packet) noexcept : packet_{packet} {}

  [[nodiscard]] auto byte() -> std::uint8_t {
    require(position_ < packet_.size(), "packet ended before expected field");
    return packet_[position_++];
  }

  [[nodiscard]] auto u16() -> std::uint16_t {
    const auto high = byte();
    return static_cast<std::uint16_t>((high << 8U) | byte());
  }

  [[nodiscard]] auto string() -> std::string {
    const auto length = u16();
    require(packet_.size() - position_ >= length, "string length prefix exceeds packet bounds");
    auto text = FuzzInput::as_string(packet_.subspan(position_, length));
    position_ += length;
    return text;
  }

  /// Checks fixed header byte and verifies remaining length equals the actual body size.
  auto header(std::uint8_t expected_first_byte) -> void {
    require(byte() == expected_first_byte, "first byte of fixed header");
    const auto decoded = mqtt::decode_remaining_length(packet_.subspan(position_));
    const auto& remaining = require_value(decoded, "remaining length must be decodable");
    position_ += remaining.byte_count;
    require(remaining.value == packet_.size() - position_,
            "remaining length must equal exact body size");
  }

  [[nodiscard]] auto rest() const -> std::string {
    return FuzzInput::as_string(packet_.subspan(position_));
  }

  [[nodiscard]] auto at_end() const noexcept -> bool { return position_ == packet_.size(); }

private:
  std::span<const std::uint8_t> packet_;
  std::size_t position_{0};
};

/// Input-sized string from 0 up to slightly beyond the protocol's 16-bit string limit.
[[nodiscard]] auto take_sized_string(FuzzInput& input) -> std::string {
  const auto length = input.take_integral<std::uint32_t>() % (generated_string_ceiling + 1);
  const auto fill = static_cast<char>(input.take_integral<std::uint8_t>());
  // Parentheses rather than braces: `std::string{length, fill}` would pick the
  // initializer_list constructor and build a two-character string.
  std::string text(length, fill);
  return text;
}

auto check_decoders(std::span<const std::uint8_t> bytes) -> void {
  if (const auto code = mqtt::decode_connack(bytes); code.has_value()) {
    require(bytes.size() == 4 && bytes[0] == 0x20U && bytes[1] == 2U && bytes[2] == 0U,
            "accepted CONNACK has exact shape");
  }

  if (const auto identifier = mqtt::decode_puback(bytes); identifier.has_value()) {
    require(bytes.size() == 4 && bytes[0] == 0x40U && bytes[1] == 2U,
            "accepted PUBACK has exact shape");
  }

  if (mqtt::is_pingresp(bytes)) {
    require(bytes.size() == 2 && bytes[0] == 0xD0U && bytes[1] == 0U,
            "accepted PINGRESP has exact shape");
  }

  if (const auto length = mqtt::decode_remaining_length(bytes); length.has_value()) {
    require(length->byte_count >= 1 && length->byte_count <= 4, "varint uses 1 to 4 bytes");
    require(length->value <= max_remaining_length, "decoded varint does not exceed ceiling");
  }
}

auto check_remaining_length(std::size_t value) -> void {
  if (value > max_remaining_length) {
    bool refused = false;

    try {
      static_cast<void>(mqtt::encode_remaining_length(value));
    } catch (const std::length_error&) {
      refused = true;
    }

    require(refused, "length above protocol ceiling must be rejected");
    return;
  }

  const auto encoded = mqtt::encode_remaining_length(value);
  const auto decoded = mqtt::decode_remaining_length(encoded);
  require(decoded.has_value() && decoded->value == value && decoded->byte_count == encoded.size(),
          "decode(encode(n)) == n across protocol range");
}

auto check_publish(const std::string& topic, const std::string& payload, std::uint16_t identifier)
    -> void {
  std::optional<mqtt::PacketBytes> packet;

  try {
    packet = mqtt::encode_publish(topic, payload, identifier);
  } catch (const std::invalid_argument&) {
    require(topic.empty() || identifier == 0U,
            "PUBLISH may only throw invalid_argument for empty topic or zero packet id");
    return;
  } catch (const std::length_error&) {
    require(topic.size() > max_string_length,
            "PUBLISH may only throw length_error for overlong topic");
    return;
  }

  require(!topic.empty() && identifier != 0U && topic.size() <= max_string_length,
          "accepted PUBLISH must satisfy protocol limits and invariants");

  PacketWalker walker{*packet};
  walker.header(0x32U); // PUBLISH, QoS 1, no DUP, no RETAIN
  require(walker.string() == topic, "encoded topic matches requested topic");
  require(walker.u16() == identifier, "packet identifier preserved");
  require(walker.rest() == payload, "payload preserved byte-for-byte");
}

auto check_connect(const mqtt::ConnectOptions& options) -> void {
  std::optional<mqtt::PacketBytes> packet;
  const bool too_long = options.client_id.size() > max_string_length ||
                        options.username.size() > max_string_length ||
                        options.password.size() > max_string_length;

  try {
    packet = mqtt::encode_connect(options);
  } catch (const std::length_error&) {
    require(too_long, "CONNECT may only throw length_error for overlong field");
    return;
  }

  // An overlong password without username is never serialized (omitted by encoder), so there
  // is nothing to reject in that case.
  const bool password_sent = !options.username.empty() && !options.password.empty();
  require(options.client_id.size() <= max_string_length &&
              options.username.size() <= max_string_length &&
              (!password_sent || options.password.size() <= max_string_length),
          "field over 65535 bytes must never be encoded");

  PacketWalker walker{*packet};
  walker.header(0x10U);
  require(walker.string() == "MQTT", "protocol name");
  require(walker.byte() == 4U, "level 4 == MQTT 3.1.1");

  const auto flags = walker.byte();
  require((flags & 0x01U) == 0U, "reserved connect flag bit must be zero");
  require(((flags & 0x02U) != 0U) == options.clean_session, "clean session preserved");
  require(walker.u16() == options.keep_alive_seconds, "keep-alive preserved");
  require(walker.string() == options.client_id, "client id preserved");

  if ((flags & 0x80U) != 0U) {
    require(walker.string() == options.username, "username preserved");
  }

  if ((flags & 0x40U) != 0U) {
    require((flags & 0x80U) != 0U, "password requires username");
    require(walker.string() == options.password, "password preserved");
  }

  require(walker.at_end(), "no trailing bytes after final CONNECT field");
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): required by the libFuzzer entry-point ABI.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  const std::span bytes{data, size};
  check_decoders(bytes);

  FuzzInput input{bytes};
  // Half the time focus near the ceiling so the fuzzer does not have to guess the boundary.
  const auto raw_length = input.take_integral<std::uint32_t>();
  const auto length = input.take_bool() ? max_remaining_length - 2 + (raw_length % 5) : raw_length;
  check_remaining_length(length);

  const auto topic = take_sized_string(input);
  const auto identifier = input.take_integral<std::uint16_t>();
  check_publish(topic, input.take_short_string(255), identifier);

  mqtt::ConnectOptions options;
  options.keep_alive_seconds = input.take_integral<std::uint16_t>();
  options.clean_session = input.take_bool();
  options.client_id = take_sized_string(input);
  options.username = input.take_bool() ? take_sized_string(input) : std::string{};
  options.password = input.take_bool() ? take_sized_string(input) : std::string{};
  check_connect(options);

  return 0;
}
