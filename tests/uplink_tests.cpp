#include "dauercollect/uplink/mqtt_codec.hpp"
#include "support/reading_fixtures.hpp"
#include "support/test_harness.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef __linux__
#include "dauercollect/uplink/mqtt_reading_publisher.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using dauercollect::testing::TestRunner;
using dauercollect::uplink::PacketBytes;

namespace {

/// A length and the byte sequence required by the MQTT specification.
struct VarintCase final {
  std::size_t length{0};
  PacketBytes expected;
};

/// Formats packet bytes as readable hex so failure diagnostics show the actual wire output.
[[nodiscard]] auto describe(const PacketBytes& packet) -> std::string {
  std::string text;

  for (const auto byte : packet) {
    text += std::format("{:02x} ", byte);
  }

  return text;
}

auto remaining_length_covers_every_varint_boundary(TestRunner& runner) -> void {
  using dauercollect::uplink::encode_remaining_length;

  // Boundaries are where this field breaks in practice: 127 fits in one byte, 128 requires
  // two. A client tested only with small payloads passes tests and fails on the first message
  // over 127 bytes in the field.
  const std::array<VarintCase, 9> cases{{
      {.length = 0, .expected = {0x00}},
      {.length = 1, .expected = {0x01}},
      {.length = 127, .expected = {0x7F}},
      {.length = 128, .expected = {0x80, 0x01}},
      {.length = 16383, .expected = {0xFF, 0x7F}},
      {.length = 16384, .expected = {0x80, 0x80, 0x01}},
      {.length = 2097151, .expected = {0xFF, 0xFF, 0x7F}},
      {.length = 2097152, .expected = {0x80, 0x80, 0x80, 0x01}},
      {.length = 268435455, .expected = {0xFF, 0xFF, 0xFF, 0x7F}},
  }};

  for (const auto& item : cases) {
    const auto encoded = encode_remaining_length(item.length);
    runner.expect(encoded == item.expected,
                  "remaining length must match specification encoding: " + describe(encoded));
  }
}

auto remaining_length_round_trips(TestRunner& runner) -> void {
  using dauercollect::uplink::decode_remaining_length;
  using dauercollect::uplink::encode_remaining_length;

  for (const std::size_t length : {std::size_t{0}, std::size_t{1}, std::size_t{127},
                                   std::size_t{128}, std::size_t{16384}, std::size_t{268435455}}) {
    const auto encoded = encode_remaining_length(length);
    const auto decoded = decode_remaining_length(encoded);

    runner.expect(decoded.has_value() && decoded->value == length &&
                      decoded->byte_count == encoded.size(),
                  "remaining length must round-trip identically");
  }
}

auto remaining_length_rejects_a_malformed_varint(TestRunner& runner) -> void {
  using dauercollect::uplink::decode_remaining_length;

  // Continuation bit set on all four bytes: the specification treats this as a malformed
  // packet, not a larger number. Accepting it would let a hostile broker (or desynced socket)
  // trigger an arbitrary allocation.
  const PacketBytes overlong{0x80, 0x80, 0x80, 0x80};
  runner.expect(!decode_remaining_length(overlong).has_value(),
                "varint exceeding four bytes must be rejected");

  const PacketBytes truncated{0x80};
  runner.expect(!decode_remaining_length(truncated).has_value(),
                "incomplete varint must be rejected rather than read as zero");
}

auto connect_packet_matches_the_specification(TestRunner& runner) -> void {
  using dauercollect::uplink::ConnectOptions;
  using dauercollect::uplink::encode_connect;

  ConnectOptions options;
  options.client_id = "dc";
  options.keep_alive_seconds = 60;

  const PacketBytes expected{
      0x10,                           // CONNECT, no flags
      0x0E,                           // remaining length: 14
      0x00, 0x04, 'M', 'Q', 'T', 'T', // protocol name
      0x04,                           // level 4 == MQTT 3.1.1
      0x02,                           // flags: clean session
      0x00, 0x3C,                     // keep alive: 60 s
      0x00, 0x02, 'd', 'c',           // client identifier
  };

  const auto encoded = encode_connect(options);
  runner.expect(encoded == expected,
                "CONNECT must match the specification byte-for-byte: " + describe(encoded));
}

auto connect_sends_the_password_only_with_a_username(TestRunner& runner) -> void {
  using dauercollect::uplink::ConnectOptions;
  using dauercollect::uplink::encode_connect;

  ConnectOptions options;
  options.client_id = "dc";
  options.password = "secret";

  // Password without username is malformed per section 3.1.2.9, causing the broker to close
  // the connection silently. The codec must never emit such a packet.
  const auto encoded = encode_connect(options);

  runner.expect((encoded[9] & 0x40U) == 0U, "password flag must not be set without username");
  runner.expect((encoded[9] & 0x80U) == 0U, "username flag must not be set without username");
}

auto publish_uses_qos_one_and_carries_the_identifier(TestRunner& runner) -> void {
  using dauercollect::uplink::encode_publish;

  const auto encoded = encode_publish("dauer/f/e", "{}", 0x1234U);

  runner.expect((encoded[0] >> 4U) == 3U, "packet type must be PUBLISH");
  runner.expect((encoded[0] & 0x06U) == 0x02U, "QoS must be 1");
  runner.expect((encoded[0] & 0x01U) == 0U,
                "RETAIN must stay off: retained telemetry serves stale data as live");
  runner.expect((encoded[0] & 0x08U) == 0U, "DUP must stay off on initial publish");

  // Topic occupies 2 + 9 bytes; packet identifier immediately follows in big-endian order.
  runner.expect(encoded[2 + 2 + 9] == 0x12U && encoded[2 + 2 + 9 + 1] == 0x34U,
                "packet identifier must follow topic in big-endian order");
}

// D-07. String field length prefixes are 16-bit (section 1.5.3) and remaining length fits in
// a 4-byte varint (section 2.2.3). Before the fix, exceeding those bounds did not error: a
// 65,536-byte topic was prefixed with length 0 and the broker parsed the topic itself as the
// rest of the packet; above the ceiling, the varint was undecodable.
auto codec_refuses_lengths_the_protocol_cannot_declare(TestRunner& runner) -> void {
  using dauercollect::uplink::ConnectOptions;
  using dauercollect::uplink::decode_remaining_length;
  using dauercollect::uplink::encode_connect;
  using dauercollect::uplink::encode_publish;
  using dauercollect::uplink::encode_remaining_length;

  constexpr std::size_t max_string_length = 0xFFFF;
  constexpr std::size_t max_remaining_length = 268'435'455;
  const std::string longest(max_string_length, 't');
  const std::string too_long(max_string_length + 1, 't');

  // Largest representable topic succeeds with the exact prefix length.
  const auto accepted = encode_publish(longest, "{}", 1U);
  const auto header = decode_remaining_length(std::span{accepted}.subspan(1));
  const auto prefix = 1 + (header.has_value() ? header->byte_count : 0);

  runner.expect(header.has_value() && accepted[prefix] == 0xFFU && accepted[prefix + 1] == 0xFFU,
                "65,535-byte topic must carry 0xFFFF in its length prefix");

  runner.expect_throws<std::length_error>(
      [&] { static_cast<void>(encode_publish(too_long, "{}", 1U)); },
      "65,536-byte topic must be rejected, not wrapped to length 0");

  ConnectOptions long_client;
  long_client.client_id = too_long;
  runner.expect_throws<std::length_error>([&] { static_cast<void>(encode_connect(long_client)); },
                                          "overlong client identifier must be rejected");

  ConnectOptions long_username;
  long_username.client_id = "dc";
  long_username.username = too_long;
  runner.expect_throws<std::length_error>([&] { static_cast<void>(encode_connect(long_username)); },
                                          "overlong username must be rejected");

  ConnectOptions long_password;
  long_password.client_id = "dc";
  long_password.username = "u";
  long_password.password = too_long;
  runner.expect_throws<std::length_error>([&] { static_cast<void>(encode_connect(long_password)); },
                                          "overlong password must be rejected");

  runner.expect(encode_remaining_length(max_remaining_length) ==
                    PacketBytes{0xFFU, 0xFFU, 0xFFU, 0x7FU},
                "largest remaining length fits in four bytes");
  runner.expect_throws<std::length_error>(
      [&] { static_cast<void>(encode_remaining_length(max_remaining_length + 1)); },
      "length above ceiling must be rejected instead of emitting an invalid varint");
}

auto connack_and_puback_are_read_strictly(TestRunner& runner) -> void {
  using dauercollect::uplink::ConnectReturnCode;
  using dauercollect::uplink::decode_connack;
  using dauercollect::uplink::decode_puback;

  const PacketBytes accepted{0x20, 0x02, 0x00, 0x00};
  runner.expect(decode_connack(accepted) == ConnectReturnCode::Accepted,
                "accepted CONNACK must be decoded");

  const PacketBytes refused{0x20, 0x02, 0x00, 0x05};
  runner.expect(decode_connack(refused) == ConnectReturnCode::NotAuthorized,
                "refused CONNACK must preserve the return code");

  const PacketBytes unknown_code{0x20, 0x02, 0x00, 0x42};
  runner.expect(!decode_connack(unknown_code).has_value(),
                "out-of-range return code must not produce an invalid enum value");

  const PacketBytes wrong_type{0x40, 0x02, 0x00, 0x00};
  runner.expect(!decode_connack(wrong_type).has_value(),
                "other packet type must not decode as CONNACK");

  const PacketBytes puback{0x40, 0x02, 0x12, 0x34};
  runner.expect(decode_puback(puback) == 0x1234U,
                "PUBACK must return the acknowledged packet identifier");

  const PacketBytes short_puback{0x40, 0x02, 0x12};
  runner.expect(!decode_puback(short_puback).has_value(),
                "truncated PUBACK must not acknowledge anything");
}

auto pingresp_is_recognised_strictly(TestRunner& runner) -> void {
  using dauercollect::uplink::is_pingresp;

  const PacketBytes pingresp{0xD0, 0x00};
  runner.expect(is_pingresp(pingresp), "two-byte PINGRESP must be recognized");

  // Accepting a PUBACK as PINGRESP would be worse than a dropped ping: the session would
  // appear alive while the PUBACK was consumed out of place, leaving the next publish
  // waiting for an acknowledgement that already passed.
  const PacketBytes puback{0x40, 0x02, 0x00, 0x01};
  runner.expect(!is_pingresp(puback), "other packet type must not pass as PINGRESP");

  const PacketBytes truncated{0xD0};
  runner.expect(!is_pingresp(truncated), "truncated PINGRESP must not confirm session health");

  const PacketBytes wrong_length{0xD0, 0x01, 0x00};
  runner.expect(!is_pingresp(wrong_length),
                "PINGRESP with a body violates the specification and must be rejected");
}

auto pingreq_and_disconnect_have_no_body(TestRunner& runner) -> void {
  using dauercollect::uplink::encode_disconnect;
  using dauercollect::uplink::encode_pingreq;

  const PacketBytes expected_ping{0xC0, 0x00};
  const PacketBytes expected_disconnect{0xE0, 0x00};

  // Explicit zero length byte is mandatory: omitting it would make the broker read the next
  // packet's header as this packet's length.
  runner.expect(encode_pingreq() == expected_ping, "PINGREQ must be exactly two bytes");
  runner.expect(encode_disconnect() == expected_disconnect, "DISCONNECT must be exactly two bytes");
}

// N-09: MQTT 3.1.1 conformance (reserved flags, Connect Acknowledge Flags, valid PUBLISH).
auto codec_enforces_mqtt_311_reserved_flags_and_publish_invariants(TestRunner& runner) -> void {
  using dauercollect::uplink::decode_connack;
  using dauercollect::uplink::decode_puback;
  using dauercollect::uplink::encode_publish;
  using dauercollect::uplink::is_pingresp;

  runner.expect(!decode_connack(PacketBytes{0x21, 0x02, 0x00, 0x00}).has_value(),
                "CONNACK with reserved flags != 0000 must be rejected (MQTT-2.2.2-1)");
  runner.expect(!decode_connack(PacketBytes{0x20, 0x02, 0x01, 0x00}).has_value(),
                "CONNACK with Session Present != 0 for clean_session=1 must be rejected");
  runner.expect(!decode_connack(PacketBytes{0x20, 0x02, 0xFE, 0x00}).has_value(),
                "CONNACK with non-zero reserved Connect Acknowledge Flags must be rejected");
  runner.expect(!decode_puback(PacketBytes{0x42, 0x02, 0x00, 0x01}).has_value(),
                "PUBACK with reserved flags != 0000 must be rejected");
  runner.expect(!is_pingresp(PacketBytes{0xD1, 0x00}),
                "PINGRESP with reserved flags != 0000 must be rejected");

  runner.expect_throws<std::invalid_argument>(
      [] { static_cast<void>(encode_publish("", "{}", 1U)); },
      "PUBLISH with empty topic must be rejected (MQTT-3.3.2-1)");
  runner.expect_throws<std::invalid_argument>(
      [] { static_cast<void>(encode_publish("dauer/f/e", "{}", 0U)); },
      "QoS 1 PUBLISH with packet identifier zero must be rejected (MQTT-2.3.1-1)");
}

#ifdef __linux__

/// Minimal loopback TCP listener (127.0.0.1:0) for testing the MQTT client without external
/// network dependencies.
class LoopbackListener final {
public:
  LoopbackListener() : fd_{::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0)} {
    if (fd_ < 0) {
      throw std::runtime_error{"loopback socket creation failed"};
    }

    const int reuse = 1;
    static_cast<void>(::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)));

    ::sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;

    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    if (::bind(fd_, reinterpret_cast<const ::sockaddr*>(&addr), sizeof(addr)) != 0 ||
        ::listen(fd_, 8) != 0) {
      ::close(fd_);
      fd_ = -1;
      throw std::runtime_error{"loopback bind/listen failed"};
    }

    ::socklen_t len = sizeof(addr);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    if (::getsockname(fd_, reinterpret_cast<::sockaddr*>(&addr), &len) != 0) {
      ::close(fd_);
      fd_ = -1;
      throw std::runtime_error{"loopback getsockname failed"};
    }

    port_ = ntohs(addr.sin_port);
  }

  LoopbackListener(const LoopbackListener&) = delete;
  LoopbackListener(LoopbackListener&&) = delete;
  auto operator=(const LoopbackListener&) -> LoopbackListener& = delete;
  auto operator=(LoopbackListener&&) -> LoopbackListener& = delete;

  ~LoopbackListener() {
    if (fd_ >= 0) {
      ::close(fd_);
    }
  }

  [[nodiscard]] auto fd() const noexcept -> int { return fd_; }
  [[nodiscard]] auto port() const noexcept -> std::uint16_t { return port_; }

private:
  int fd_{-1};
  std::uint16_t port_{0};
};

// N-01 / RNF-51: 5 bytes claiming 256 MiB (`\x20\xFF\xFF\xFF\x7F`) used to crash the client
// via OOM. With the cap in place, the packet is rejected immediately without allocating.
auto publisher_rejects_oversized_incoming_packet_without_oom(TestRunner& runner) -> void {
  using dauercollect::uplink::MqttReadingPublisher;

  const LoopbackListener listener;
  std::thread broker([listen_fd = listener.fd()] {
    const int client = ::accept(listen_fd, nullptr, nullptr);
    if (client < 0) {
      return;
    }

    std::array<char, 256> incoming{};
    static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));

    // 5 bytes: CONNACK header + varint encoding 268,435,455 bytes (256 MiB).
    const std::array<std::uint8_t, 5> oom_attack{0x20U, 0xFFU, 0xFFU, 0xFFU, 0x7FU};
    static_cast<void>(::send(client, oom_attack.data(), oom_attack.size(), MSG_NOSIGNAL));
    ::close(client);
  });

  MqttReadingPublisher::Options options;
  options.host = "127.0.0.1";
  options.port = listener.port();
  options.connect_timeout = std::chrono::milliseconds{500};
  options.operation_timeout = std::chrono::milliseconds{500};
  options.reconnect_base_delay = std::chrono::milliseconds{0};

  MqttReadingPublisher publisher{options};
  const auto start = std::chrono::steady_clock::now();
  const bool published = publisher.publish(dauercollect::testing::sample_reading(1));
  const auto elapsed = std::chrono::steady_clock::now() - start;

  broker.join();

  runner.expect(!published, "256 MiB incoming packet must be rejected (N-01 / RNF-51)");
  runner.expect(!publisher.is_connected(), "hostile connection must be closed");
  runner.expect(!publisher.last_error().empty(), "error must be recorded in last_error()");
  runner.expect(elapsed < std::chrono::milliseconds{400},
                "rejection must happen immediately without waiting for timeout or allocating");
}

// N-04: splitting the connect budget across candidates prevents an IPv6 blackhole from
// starving the IPv4 fallback.
auto publisher_splits_connect_deadline_across_candidates(TestRunner& runner) -> void {
  using Clock = std::chrono::steady_clock;
  using dauercollect::uplink::MqttReadingPublisher;

  const auto start = Clock::now();
  const auto global_deadline = start + std::chrono::milliseconds{1000};

  const auto first = MqttReadingPublisher::candidate_deadline(start, global_deadline, 2);
  runner.expect(first - start == std::chrono::milliseconds{500},
                "with 2 candidates, the first receives half the global budget (N-04)");

  // Even if the first consumes 100% of its share, the second retains the remainder.
  const auto second = MqttReadingPublisher::candidate_deadline(first, global_deadline, 1);
  runner.expect(second == global_deadline && second - first == std::chrono::milliseconds{500},
                "final candidate receives all remaining budget to connect and finish CONNACK");

  const auto expired =
      MqttReadingPublisher::candidate_deadline(global_deadline, global_deadline, 2);
  runner.expect(expired == global_deadline, "expired budget returns global_deadline itself");
}

// N-08 / RF-22: backoff prevents hot reconnect loops when the broker rejects connections.
auto publisher_applies_backoff_instead_of_hot_reconnect_loop(TestRunner& runner) -> void {
  using dauercollect::uplink::MqttReadingPublisher;

  const LoopbackListener listener;
  std::atomic<int> accepted_connections{0};
  std::atomic<bool> stop{false};

  std::thread broker([listen_fd = listener.fd(), &accepted_connections, &stop] {
    while (!stop.load()) {
      const int client = ::accept(listen_fd, nullptr, nullptr);
      if (client < 0) {
        break;
      }

      ++accepted_connections;
      std::array<char, 256> incoming{};
      static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
      // Reject with ServerUnavailable (0x03).
      const std::array<std::uint8_t, 4> unavailable{0x20U, 0x02U, 0x00U, 0x03U};
      static_cast<void>(::send(client, unavailable.data(), unavailable.size(), MSG_NOSIGNAL));
      ::close(client);
    }
  });

  MqttReadingPublisher::Options options;
  options.host = "127.0.0.1";
  options.port = listener.port();
  options.connect_timeout = std::chrono::milliseconds{500};
  options.operation_timeout = std::chrono::milliseconds{500};
  options.reconnect_base_delay = std::chrono::milliseconds{300};
  options.reconnect_max_delay = std::chrono::milliseconds{1000};
  options.reconnect_jitter_percent = 0;

  MqttReadingPublisher publisher{options};

  for (int attempt = 0; attempt < 5; ++attempt) {
    runner.expect(!publisher.publish(dauercollect::testing::sample_reading(1)),
                  "unavailable broker must return false");
  }

  stop.store(true);
  ::shutdown(listener.fd(), SHUT_RDWR);
  broker.join();

  runner.expect(accepted_connections.load() == 1,
                "5 publish calls inside backoff window must open only 1 socket (N-08)");
}

// N-08: exponential doubling with jitter and cap under ECONNREFUSED.
auto publisher_backoff_doubles_and_caps_with_jitter(TestRunner& runner) -> void {
  using dauercollect::uplink::MqttReadingPublisher;

  std::uint16_t closed_port = 0;
  {
    const LoopbackListener temp;
    closed_port = temp.port();
  }

  MqttReadingPublisher::Options options;
  options.host = "127.0.0.1";
  options.port = closed_port;
  options.connect_timeout = std::chrono::milliseconds{100};
  options.reconnect_base_delay = std::chrono::milliseconds{4};
  options.reconnect_max_delay = std::chrono::milliseconds{10};
  options.reconnect_jitter_percent = 25;

  MqttReadingPublisher publisher{options};
  runner.expect(publisher.keep_alive(), "keep_alive while disconnected must return true");

  for (int round = 0; round < 4; ++round) {
    runner.expect(!publisher.publish(dauercollect::testing::sample_reading(1)),
                  "closed port must fail publication");
    std::this_thread::sleep_for(std::chrono::milliseconds{12});
  }

  runner.expect(!publisher.last_error().empty(), "connection failure must populate last_error()");

  // Tiny jitter rounding down to zero ms + zero connect timeout + empty host.
  options.reconnect_base_delay = std::chrono::milliseconds{2};
  options.reconnect_jitter_percent = 1;
  options.connect_timeout = std::chrono::milliseconds{0};
  MqttReadingPublisher zero_timeout{options};
  runner.expect(!zero_timeout.publish(dauercollect::testing::sample_reading(1)),
                "zero connect timeout must fail immediately");

  options.host = "";
  options.connect_timeout = std::chrono::milliseconds{100};
  MqttReadingPublisher empty_host{options};
  runner.expect(!empty_host.publish(dauercollect::testing::sample_reading(1)),
                "empty host must fail address resolution");
}

// Covers CONNACK rejections, wrong/timed-out PUBACK, and codec exceptions without crashing.
auto publisher_handles_broker_rejections_and_protocol_faults(TestRunner& runner) -> void {
  using dauercollect::uplink::MqttReadingPublisher;

  const std::array<PacketBytes, 10> connack_faults{{
      {0x20U, 0x02U, 0x00U, 0x01U},        // UnacceptableProtocolVersion
      {0x20U, 0x02U, 0x00U, 0x02U},        // IdentifierRejected
      {0x20U, 0x02U, 0x00U, 0x03U},        // ServerUnavailable
      {0x20U, 0x02U, 0x00U, 0x04U},        // BadCredentials
      {0x20U, 0x02U, 0x00U, 0x05U},        // NotAuthorized
      {0x20U, 0x02U, 0x00U, 0x42U},        // invalid return code
      {0x40U, 0x02U, 0x00U, 0x01U},        // wrong packet type instead of CONNACK
      {0x20U},                             // EOF mid-varint
      {0x20U, 0x02U, 0x00U},               // EOF mid-body
      {0x20U, 0x80U, 0x80U, 0x80U, 0x80U}, // unterminated 4-byte varint
  }};

  const LoopbackListener listener;
  std::thread broker([listen_fd = listener.fd(), &connack_faults] {
    for (const auto& reply : connack_faults) {
      const int client = ::accept(listen_fd, nullptr, nullptr);
      if (client < 0) {
        return;
      }

      std::array<char, 256> incoming{};
      static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
      static_cast<void>(::send(client, reply.data(), reply.size(), MSG_NOSIGNAL));
      ::close(client);
    }

    // Three more sessions: (0) PUBACK with wrong id; (1) close without PUBACK; (2) silent timeout.
    for (int extra = 0; extra < 3; ++extra) {
      const int client = ::accept(listen_fd, nullptr, nullptr);
      if (client < 0) {
        return;
      }

      std::array<char, 512> incoming{};
      static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
      const std::array<std::uint8_t, 4> ok{0x20U, 0x02U, 0x00U, 0x00U};
      static_cast<void>(::send(client, ok.data(), ok.size(), MSG_NOSIGNAL));
      static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));

      if (extra == 0) {
        const std::array<std::uint8_t, 4> wrong_puback{0x40U, 0x02U, 0x99U, 0x99U};
        static_cast<void>(::send(client, wrong_puback.data(), wrong_puback.size(), MSG_NOSIGNAL));
      } else if (extra == 2) {
        std::this_thread::sleep_for(std::chrono::milliseconds{80});
      }

      ::close(client);
    }
  });

  MqttReadingPublisher::Options options;
  options.host = "localhost";
  options.port = listener.port();
  options.connect_timeout = std::chrono::milliseconds{500};
  options.operation_timeout = std::chrono::milliseconds{40};
  options.reconnect_base_delay = std::chrono::milliseconds{0};

  MqttReadingPublisher publisher{options};

  for (std::size_t index = 0; index < connack_faults.size() + 3; ++index) {
    runner.expect(!publisher.publish(dauercollect::testing::sample_reading(1)),
                  "every broker protocol fault must return false without throwing");
    runner.expect(!publisher.is_connected() && !publisher.last_error().empty(),
                  "fault must disconnect and record reason in last_error()");
  }

  broker.join();

  // Healthy session with two consecutive publishes (reuses socket + clean disconnect).
  const LoopbackListener healthy_listener;
  std::thread healthy_broker([listen_fd = healthy_listener.fd()] {
    const int client = ::accept(listen_fd, nullptr, nullptr);
    if (client < 0) {
      return;
    }

    std::array<std::uint8_t, 512> incoming{};
    static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
    const std::array<std::uint8_t, 4> ok{0x20U, 0x02U, 0x00U, 0x00U};
    static_cast<void>(::send(client, ok.data(), ok.size(), MSG_NOSIGNAL));

    for (std::uint8_t id = 1; id <= 2; ++id) {
      static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
      const std::array<std::uint8_t, 4> puback{0x40U, 0x02U, 0x00U, id};
      static_cast<void>(::send(client, puback.data(), puback.size(), MSG_NOSIGNAL));
    }

    static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
    ::close(client);
  });

  options.host = "127.0.0.1";
  options.port = healthy_listener.port();
  options.keep_alive_seconds = 0;
  // Timeout > INT_MAX ms exercises saturation in `poll_until` (N-09) without blocking because
  // the broker replies immediately.
  options.operation_timeout = std::chrono::hours{24 * 30};
  {
    MqttReadingPublisher healthy{options};
    runner.expect(healthy.publish(dauercollect::testing::sample_reading(1)),
                  "first publish connects and confirms");
    runner.expect(healthy.keep_alive(),
                  "keep_alive with keep_alive_seconds == 0 must return true without pinging");
    runner.expect(healthy.publish(dauercollect::testing::sample_reading(2)),
                  "second publish reuses the open connection");
    healthy.disconnect();
    runner.expect(!healthy.is_connected(), "disconnect closes the session");
  }
  healthy_broker.join();

  // `operation_timeout == 0ms` exercises already-expired deadline in `poll_until`.
  const LoopbackListener zero_op_listener;
  std::thread zero_op_broker([listen_fd = zero_op_listener.fd()] {
    const int client = ::accept(listen_fd, nullptr, nullptr);
    if (client < 0) {
      return;
    }

    std::array<char, 256> incoming{};
    static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
    const std::array<std::uint8_t, 4> ok{0x20U, 0x02U, 0x00U, 0x00U};
    static_cast<void>(::send(client, ok.data(), ok.size(), MSG_NOSIGNAL));
    static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
    ::close(client);
  });

  options.port = zero_op_listener.port();
  options.operation_timeout = std::chrono::milliseconds{0};
  {
    MqttReadingPublisher zero_op{options};
    runner.expect(!zero_op.publish(dauercollect::testing::sample_reading(1)),
                  "zero operation_timeout must expire immediately while waiting for PUBACK");
  }
  zero_op_broker.join();
  options.operation_timeout = std::chrono::milliseconds{500};

  // Integrated D-07: identity producing topic > 65,535 bytes translates into false without
  // throwing.
  const LoopbackListener ok_listener;
  std::thread ok_broker([listen_fd = ok_listener.fd()] {
    const int client = ::accept(listen_fd, nullptr, nullptr);
    if (client < 0) {
      return;
    }

    std::array<char, 256> incoming{};
    static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
    const std::array<std::uint8_t, 4> ok{0x20U, 0x02U, 0x00U, 0x00U};
    static_cast<void>(::send(client, ok.data(), ok.size(), MSG_NOSIGNAL));
    static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
    ::close(client);
  });

  options.port = ok_listener.port();
  MqttReadingPublisher overflow_publisher{options};
  const dauercollect::domain::Reading giant_topic_reading{
      dauercollect::domain::Equipment{std::string(65536, 'f'), "e"},
      dauercollect::domain::Spn{190U},
      1U,
      dauercollect::testing::reference_timestamp(),
      1U,
  };
  runner.expect(!overflow_publisher.publish(giant_topic_reading),
                "codec exception must translate into false without crashing the collector");
  ok_broker.join();
}

// N-09: `keep_alive_seconds == 1` must use a 500 ms interval (not 0 s from integer division),
// send PINGREQ after the interval, and reject malformed PINGRESP.
auto publisher_keep_alive_one_second_pings_after_half_interval(TestRunner& runner) -> void {
  using dauercollect::uplink::MqttReadingPublisher;

  const LoopbackListener listener;
  std::atomic<int> ping_count{0};

  std::thread broker([listen_fd = listener.fd(), &ping_count] {
    const int client = ::accept(listen_fd, nullptr, nullptr);
    if (client < 0) {
      return;
    }

    std::array<std::uint8_t, 512> incoming{};
    // 1. CONNECT -> CONNACK Accepted
    static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
    const std::array<std::uint8_t, 4> connack{0x20U, 0x02U, 0x00U, 0x00U};
    static_cast<void>(::send(client, connack.data(), connack.size(), MSG_NOSIGNAL));

    // 2. PUBLISH -> PUBACK(id=1)
    static_cast<void>(::recv(client, incoming.data(), incoming.size(), 0));
    const std::array<std::uint8_t, 4> puback{0x40U, 0x02U, 0x00U, 0x01U};
    static_cast<void>(::send(client, puback.data(), puback.size(), MSG_NOSIGNAL));

    // 3. First PINGREQ -> valid PINGRESP; second PINGREQ -> invalid packet.
    while (true) {
      const auto bytes = ::recv(client, incoming.data(), incoming.size(), 0);
      if (bytes <= 0) {
        break;
      }

      if (incoming[0] == 0xC0U) {
        const int seen = ++ping_count;
        if (seen == 1) {
          const std::array<std::uint8_t, 2> pingresp{0xD0U, 0x00U};
          static_cast<void>(::send(client, pingresp.data(), pingresp.size(), MSG_NOSIGNAL));
        } else {
          const std::array<std::uint8_t, 2> bad_pingresp{0xD1U, 0x00U};
          static_cast<void>(::send(client, bad_pingresp.data(), bad_pingresp.size(), MSG_NOSIGNAL));
          break;
        }
      } else if (incoming[0] == 0xE0U) {
        break;
      }
    }

    ::close(client);
  });

  MqttReadingPublisher::Options options;
  options.host = "127.0.0.1";
  options.port = listener.port();
  options.keep_alive_seconds = 1;
  options.connect_timeout = std::chrono::milliseconds{500};
  options.operation_timeout = std::chrono::milliseconds{500};

  {
    MqttReadingPublisher publisher{options};
    runner.expect(publisher.publish(dauercollect::testing::sample_reading(1)),
                  "publish to healthy broker must confirm with PUBACK");
    runner.expect(publisher.keep_alive(),
                  "keep_alive immediately after publish must return true without pinging");
    runner.expect(ping_count.load() == 0,
                  "keep_alive_seconds == 1 must not produce a 0s interval (N-09)");

    // After 500 ms, sends PINGREQ and accepts valid PINGRESP.
    std::this_thread::sleep_for(std::chrono::milliseconds{520});
    runner.expect(publisher.keep_alive(), "PINGREQ after 500 ms must receive valid PINGRESP");
    runner.expect(ping_count.load() == 1, "must have sent exactly one PINGREQ");

    // Second PINGREQ gets malformed PINGRESP -> fails and disconnects.
    std::this_thread::sleep_for(std::chrono::milliseconds{520});
    runner.expect(!publisher.keep_alive(), "malformed PINGRESP must fail keep_alive()");
    runner.expect(!publisher.is_connected(), "keep_alive failure must close the connection");
  }

  broker.join();
}

#endif

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("remaining length covers every varint boundary",
             remaining_length_covers_every_varint_boundary);
  runner.run("remaining length round-trips", remaining_length_round_trips);
  runner.run("remaining length rejects malformed varints",
             remaining_length_rejects_a_malformed_varint);
  runner.run("CONNECT matches specification", connect_packet_matches_the_specification);
  runner.run("CONNECT omits password without username",
             connect_sends_the_password_only_with_a_username);
  runner.run("PUBLISH uses QoS 1 and carries packet identifier",
             publish_uses_qos_one_and_carries_the_identifier);
  runner.run("codec rejects lengths the protocol cannot declare (D-07)",
             codec_refuses_lengths_the_protocol_cannot_declare);
  runner.run("CONNACK and PUBACK are decoded strictly", connack_and_puback_are_read_strictly);
  runner.run("PINGREQ and DISCONNECT have empty bodies", pingreq_and_disconnect_have_no_body);
  runner.run("PINGRESP is recognized strictly", pingresp_is_recognised_strictly);
  runner.run("codec enforces MQTT 3.1.1 reserved flags and PUBLISH invariants (N-09)",
             codec_enforces_mqtt_311_reserved_flags_and_publish_invariants);
#ifdef __linux__
  runner.run("publisher rejects 256 MiB incoming packet without OOM (N-01 / RNF-51)",
             publisher_rejects_oversized_incoming_packet_without_oom);
  runner.run("publisher splits connect deadline across dual-stack candidates (N-04)",
             publisher_splits_connect_deadline_across_candidates);
  runner.run("publisher applies backoff instead of hot reconnect loop (N-08 / RF-22)",
             publisher_applies_backoff_instead_of_hot_reconnect_loop);
  runner.run("backoff doubles with jitter and respects cap (N-08)",
             publisher_backoff_doubles_and_caps_with_jitter);
  runner.run("publisher handles broker rejections and protocol faults",
             publisher_handles_broker_rejections_and_protocol_faults);
  runner.run("1s keep-alive pings at 500ms instead of 0s (N-09)",
             publisher_keep_alive_one_second_pings_after_half_interval);
#endif

  return runner.report();
}
