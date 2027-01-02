#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/acquisition/simulated_reading_source.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "support/reading_fixtures.hpp"
#include "support/test_harness.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef __linux__
#include "dauercollect/acquisition/socketcan_reading_source.hpp"

#include <linux/can.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using dauercollect::acquisition::CanFrame;
using dauercollect::domain::Spn;
using dauercollect::testing::TestRunner;

namespace {

/// EEC1 with priority 3, source 0: 1500 rpm engine speed and 25% torque.
[[nodiscard]] auto eec1_frame() -> CanFrame {
  return CanFrame{.identifier = 0x0CF00400U,
                  .data = {0xFF, 0x7D, 0x96, 0xE0, 0x2E, 0x00, 0xFF, 0xFF},
                  .length = 8};
}

[[nodiscard]] auto
raw_value_of(const std::vector<dauercollect::acquisition::DecodedSignal>& signals, Spn spn)
    -> std::optional<std::uint64_t> {
  const auto found =
      std::ranges::find_if(signals, [spn](const auto& signal) { return signal.spn == spn; });

  if (found == signals.end()) {
    return std::nullopt;
  }

  return found->raw_value;
}

auto header_splits_a_broadcast_identifier(TestRunner& runner) -> void {
  const auto header = dauercollect::acquisition::decode_header(0x0CF00400U);

  runner.expect(header.priority == 3U, "priority must come from the top three bits");
  runner.expect(header.parameter_group_number == 61444U, "EEC1 must decode to PGN 61444");
  runner.expect(header.source_address == 0x00U, "source address must come from the low byte");
  runner.expect(!header.destination_address.has_value(),
                "broadcast PGN (PDU2) must have no destination");
}

auto header_keeps_destination_out_of_an_addressed_pgn(TestRunner& runner) -> void {
  // PDU1: format 0xEA (234 < 240), destination 0x21, source 0x00. The PGN is 0xEA00, and the
  // destination is *not* part of it. Folding destination into PGN would make every node pair
  // look like a distinct parameter group and break every PGN lookup table.
  const auto header = dauercollect::acquisition::decode_header(0x18EA2100U);

  runner.expect(header.parameter_group_number == 0xEA00U,
                "addressed PGN must exclude the destination byte");
  runner.expect(header.destination_address == 0x21U,
                "following byte must become the destination address");
  runner.expect(header.source_address == 0x00U, "source address must remain in the low byte");
}

auto header_carries_the_data_page_bits(TestRunner& runner) -> void {
  // Data page bit set (bit 24): PGN must increase by 0x10000 rather than ignoring the bit.
  const auto header = dauercollect::acquisition::decode_header(0x19F00400U);

  runner.expect(header.parameter_group_number == 0x1F004U,
                "data page bit must be included in the assembled PGN");
}

auto frame_decodes_the_signals_it_carries(TestRunner& runner) -> void {
  const auto signals = dauercollect::acquisition::decode_frame(eec1_frame());

  runner.expect(signals.size() == 2, "EEC1 must yield both supported SPNs");

  // 0x2EE0 == 12000; at 0.125 rpm/bit that is 1500 rpm. The value intentionally stays raw:
  // scaling here would irreversibly lose the original bus representation.
  runner.expect(raw_value_of(signals, Spn{190U}) == 12000U,
                "engine speed must decode as unscaled little-endian");
  runner.expect(raw_value_of(signals, Spn{513U}) == 0x96U,
                "torque must decode from byte 3 without offset");
}

auto byte_order_is_little_endian(TestRunner& runner) -> void {
  // Swapped bytes: 0xE0 0x2E reads 12000, while 0x2E 0xE0 reads 57390. Both can look like
  // plausible RPM magnitudes, so endianness requires an explicit test.
  const CanFrame swapped{.identifier = 0x0CF00400U,
                         .data = {0xFF, 0x7D, 0x96, 0x2E, 0xE0, 0x00, 0xFF, 0xFF},
                         .length = 8};
  const auto signals = dauercollect::acquisition::decode_frame(swapped);

  runner.expect(raw_value_of(signals, Spn{190U}) == 57390U,
                "lowest-addressed byte must be least significant");
}

auto unavailable_and_error_markers_are_not_measurements(TestRunner& runner) -> void {
  using dauercollect::acquisition::decode_frame;

  // ET1 with coolant marked unavailable (0xFF) and fuel temperature marked sensor error
  // (0xFE). Publishing those sentinels would report 255 and 254 degrees whenever a sensor is
  // absent.
  const CanFrame et1{.identifier = 0x18FEEE00U,
                     .data = {0xFF, 0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
                     .length = 8};

  runner.expect(decode_frame(et1).empty(),
                "unavailable and error markers must not become readings");

  const CanFrame partial{.identifier = 0x18FEEE00U,
                         .data = {0x7D, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
                         .length = 8};
  const auto signals = decode_frame(partial);

  runner.expect(signals.size() == 1 && raw_value_of(signals, Spn{110U}) == 0x7DU,
                "one absent sensor must not discard other valid signals in the same frame");
}

auto unknown_pgn_is_ignored_without_error(TestRunner& runner) -> void {
  // A real bus carries dozens of groups this collector does not track. Treating them as
  // errors would flood logs without any actionable remedy.
  const CanFrame unknown{.identifier = 0x18FF0000U,
                         .data = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08},
                         .length = 8};

  runner.expect(dauercollect::acquisition::decode_frame(unknown).empty(),
                "unknown PGN must return an empty list, not an error");
}

auto short_frame_does_not_read_past_its_data(TestRunner& runner) -> void {
  // 2-byte frame declaring EEC1: the engine speed field starts at byte 3 and is absent.
  const CanFrame truncated{.identifier = 0x0CF00400U,
                           .data = {0xFF, 0x7D, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
                           .length = 2};

  runner.expect(dauercollect::acquisition::decode_frame(truncated).empty(),
                "field extending beyond declared frame length must not be read");
}

auto simulated_source_is_deterministic(TestRunner& runner) -> void {
  using dauercollect::acquisition::SimulatedReadingSource;

  SimulatedReadingSource source{
      SimulatedReadingSource::Options{.equipment = dauercollect::testing::sample_equipment(),
                                      .frames = {eec1_frame()},
                                      .start = dauercollect::testing::reference_timestamp(),
                                      .step = std::chrono::milliseconds{100},
                                      .repeat = false}};

  const auto first = source.next_reading();
  const auto second = source.next_reading();
  const auto third = source.next_reading();

  runner.expect(first.has_value() && second.has_value(),
                "one frame with two SPNs must yield two readings");
  runner.expect(!third.has_value(), "exhausted source must return nullopt");
  runner.expect(!source.has_pending_data(), "simulated source does not signal pending socket data");
  runner.expect(source.sequences().last_issued(dauercollect::testing::sample_equipment()) == 2U,
                "sequences() must reflect the last sequence emitted by the simulated source");

  if (!first.has_value() || !second.has_value()) {
    return;
  }

  runner.expect(first.value().sequence() == 1U && second.value().sequence() == 2U,
                "readings must receive strictly increasing sequences");
  runner.expect(first.value().timestamp() == dauercollect::testing::reference_timestamp(),
                "timestamp must come from configured start, never the host clock");
}

auto simulated_source_never_repeats_a_timestamp_when_looping(TestRunner& runner) -> void {
  using dauercollect::acquisition::SimulatedReadingSource;

  SimulatedReadingSource source{
      SimulatedReadingSource::Options{.equipment = dauercollect::testing::sample_equipment(),
                                      .frames = {eec1_frame()},
                                      .start = dauercollect::testing::reference_timestamp(),
                                      .step = std::chrono::milliseconds{100},
                                      .repeat = true}};

  // Multiple passes over the same list. Computing timestamps from frame index would emit
  // fresh readings with stale timestamps on the second pass.
  std::vector<dauercollect::domain::Timestamp> seen;

  for (int index = 0; index < 6; ++index) {
    const auto reading = source.next_reading();
    runner.expect(reading.has_value(), "repeating source must not exhaust");

    if (reading.has_value()) {
      seen.push_back(reading.value().timestamp());
    }
  }

  runner.expect(seen.size() == 6 && seen.front() < seen.back(),
                "timestamps must advance across list wrap-arounds");
}

auto simulated_source_with_no_decodable_frame_ends_instead_of_hanging(TestRunner& runner) -> void {
  using dauercollect::acquisition::SimulatedReadingSource;

  // Repeat enabled with zero decodable frames: scanning for the next signal would loop
  // forever unless construction detects that nothing can be produced.
  SimulatedReadingSource source{SimulatedReadingSource::Options{
      .equipment = dauercollect::testing::sample_equipment(),
      .frames = {CanFrame{.identifier = 0x18FF0000U, .data = {}, .length = 8}},
      .start = dauercollect::testing::reference_timestamp(),
      .step = std::chrono::milliseconds{100},
      .repeat = true}};

  runner.expect(!source.next_reading().has_value(),
                "list with no decodable signals must terminate instead of hanging");
}

auto paced_source_waits_between_frames(TestRunner& runner) -> void {
  using dauercollect::acquisition::SimulatedReadingSource;

  // One-hour step: both signals from the first frame emit immediately, while the next frame
  // will not be released for an hour. The test avoids timing flakiness because four calls
  // always finish well under an hour.
  SimulatedReadingSource source{
      SimulatedReadingSource::Options{.equipment = dauercollect::testing::sample_equipment(),
                                      .frames = {eec1_frame(), eec1_frame()},
                                      .start = dauercollect::testing::reference_timestamp(),
                                      .step = std::chrono::hours{1},
                                      .repeat = false,
                                      .paced = true}};

  runner.expect(source.next_reading().has_value(), "first signal of frame emits immediately");
  runner.expect(source.next_reading().has_value(),
                "second signal of the same frame does not wait: the frame arrived whole");
  runner.expect(!source.next_reading().has_value(),
                "next frame must wait for the configured pacing interval");
}

// N-09: `decode_frame` preserves Source Address to distinguish multiple ECUs on the same PGN.
auto decoded_signals_preserve_source_address(TestRunner& runner) -> void {
  const CanFrame ecu_engine{.identifier = 0x0CF00400U,
                            .data = {0xFF, 0x7D, 0x96, 0xE0, 0x2E, 0x00, 0xFF, 0xFF},
                            .length = 8};
  const CanFrame ecu_aux{.identifier = 0x0CF00421U,
                         .data = {0xFF, 0x7D, 0x96, 0xE0, 0x2E, 0x00, 0xFF, 0xFF},
                         .length = 8};

  const auto engine_signals = dauercollect::acquisition::decode_frame(ecu_engine);
  const auto aux_signals = dauercollect::acquisition::decode_frame(ecu_aux);

  runner.expect(engine_signals.size() == 2 && engine_signals[0].source_address == 0x00U &&
                    engine_signals[1].source_address == 0x00U,
                "engine signals must carry SA 0x00 (N-09)");
  runner.expect(aux_signals.size() == 2 && aux_signals[0].source_address == 0x21U &&
                    aux_signals[1].source_address == 0x21U,
                "auxiliary ECU signals must carry SA 0x21 (N-09)");
}

#ifdef __linux__

[[nodiscard]] auto make_raw_can_frame(std::uint32_t can_id, const std::array<std::uint8_t, 8>& data,
                                      std::uint8_t dlc = 8U) -> ::can_frame {
  ::can_frame raw{};
  raw.can_id = can_id;
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
  raw.can_dlc = dlc;
  std::ranges::copy(data, std::begin(raw.data));
  return raw;
}

[[nodiscard]] auto matches_any_filter(const std::vector<::can_filter>& filters,
                                      std::uint32_t can_id) noexcept -> bool {
  return std::ranges::any_of(filters, [can_id](const ::can_filter& filter) {
    return (can_id & filter.can_mask) == (filter.can_id & filter.can_mask);
  });
}

// N-03: CAN_RAW_FILTER rules match every supported PGN and block unrelated bus noise in kernel.
auto socketcan_pgn_filters_match_only_supported_j1939_pgns(TestRunner& runner) -> void {
  using dauercollect::acquisition::SocketCanReadingSource;

  const auto filters = SocketCanReadingSource::build_pgn_filters();
  runner.expect(filters.size() == dauercollect::acquisition::supported_pgns().size(),
                "must emit one CAN_RAW filter per supported PGN (N-03)");

  // EEC1 with varying priorities and source addresses must pass.
  runner.expect(matches_any_filter(filters, CAN_EFF_FLAG | 0x0CF00400U),
                "EEC1 SA 0x00 must pass filter");
  runner.expect(matches_any_filter(filters, CAN_EFF_FLAG | 0x18F00421U),
                "EEC1 with another priority and SA must pass filter");
  runner.expect(matches_any_filter(filters, CAN_EFF_FLAG | 0x18FEEE00U), "ET1 must pass filter");

  // Standard 11-bit frames, RTR, different data page, and unknown PGNs must be blocked.
  runner.expect(!matches_any_filter(filters, 0x00000123U),
                "standard 11-bit CAN frame must not pass J1939 filter");
  runner.expect(!matches_any_filter(filters, CAN_EFF_FLAG | CAN_RTR_FLAG | 0x0CF00400U),
                "RTR frame must not pass filter");
  runner.expect(!matches_any_filter(filters, CAN_EFF_FLAG | 0x19F00400U),
                "different data page bit must not match EEC1");
  runner.expect(!matches_any_filter(filters, CAN_EFF_FLAG | 0x18FF0000U),
                "unsupported proprietary PGN must be dropped in kernel");

  const auto sa_filtered = SocketCanReadingSource::build_pgn_filters(std::uint8_t{0x00U});
  runner.expect(matches_any_filter(sa_filtered, CAN_EFF_FLAG | 0x0CF00400U),
                "SA filter must accept configured ECU");
  runner.expect(!matches_any_filter(sa_filtered, CAN_EFF_FLAG | 0x0CF00421U),
                "SA filter must reject another ECU broadcasting the same PGN (N-09)");
}

// N-09: interface names >= IFNAMSIZ were silently truncated into `ifreq.ifr_name`.
auto socketcan_rejects_empty_or_overlong_interface_name(TestRunner& runner) -> void {
  using dauercollect::acquisition::SocketCanReadingSource;

  runner.expect_throws<std::invalid_argument>(
      [] {
        return SocketCanReadingSource{SocketCanReadingSource::Options{
            .interface_name = "", .equipment = dauercollect::testing::sample_equipment()}};
      },
      "empty CAN interface name must be rejected");

  runner.expect_throws<std::invalid_argument>(
      [] {
        return SocketCanReadingSource{SocketCanReadingSource::Options{
            .interface_name = "vcan_overlong_name_xx",
            .equipment = dauercollect::testing::sample_equipment()}};
      },
      "CAN interface name >= 16 characters must be rejected without truncation (N-09)");

  runner.expect_throws<std::runtime_error>(
      [] {
        return SocketCanReadingSource{SocketCanReadingSource::Options{
            .interface_name = "dc_no_if_0",
            .equipment = dauercollect::testing::sample_equipment()}};
      },
      "non-existent CAN interface must throw runtime_error");

  runner.expect_throws<std::runtime_error>(
      [] {
        return SocketCanReadingSource{SocketCanReadingSource::Options{
            .interface_name = "lo", .equipment = dauercollect::testing::sample_equipment()}};
      },
      "binding SocketCAN to non-CAN loopback interface must throw runtime_error");

  runner.expect_throws<std::invalid_argument>(
      [] {
        return SocketCanReadingSource::from_descriptor(
            -1, SocketCanReadingSource::Options{.interface_name = "testcan0",
                                                .equipment =
                                                    dauercollect::testing::sample_equipment()});
      },
      "from_descriptor must reject negative descriptor");
}

// N-02: two SPNs from the same 8-byte CAN frame must receive the exact same acquisition
// timestamp even when consumption is interleaved by a slow `fsync`.
auto socketcan_assigns_reception_timestamp_to_all_signals_in_frame(TestRunner& runner) -> void {
  using dauercollect::acquisition::SocketCanReadingSource;

  std::array<int, 2> pair{};

  if (::socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, pair.data()) != 0) {
    runner.expect(false, "failed to create socketpair for SocketCAN test");
    return;
  }

  auto source = SocketCanReadingSource::from_descriptor(
      pair[0],
      SocketCanReadingSource::Options{.interface_name = "testcan0",
                                      .equipment = dauercollect::testing::sample_equipment(),
                                      .frames_per_batch = 8});

  const auto eec1 =
      make_raw_can_frame(CAN_EFF_FLAG | 0x0CF00400U, {0xFF, 0x7D, 0x96, 0xE0, 0x2E, 0, 0xFF, 0xFF});
  const auto sent = ::send(pair[1], &eec1, sizeof(eec1), 0);
  ::close(pair[1]);

  runner.expect(std::cmp_equal(sent, sizeof(eec1)), "EEC1 frame must be sent");

  const auto first = source.next_reading();
  // Simulate `fsync()` latency between consuming the first and second SPNs of the same frame.
  std::this_thread::sleep_for(std::chrono::milliseconds{15});
  const auto second = source.next_reading();

  runner.expect(first.has_value() && second.has_value(), "EEC1 must yield both SPNs (513 and 190)");

  if (first.has_value() && second.has_value()) {
    runner.expect(first->timestamp() == second->timestamp(),
                  "SPNs from the same CAN frame must share the reception timestamp (N-02)");
  }
}

// N-03: a burst of ignored frames must neither exhaust the decoded-frame budget before valid
// frames nor trigger an idle sleep while pending frames remain in the socket.
auto socketcan_does_not_starve_valid_frames_behind_ignored_traffic(TestRunner& runner) -> void {
  using dauercollect::acquisition::SocketCanReadingSource;

  std::array<int, 2> pair{};

  if (::socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, pair.data()) != 0) {
    runner.expect(false, "failed to create socketpair for starvation test");
    return;
  }

  auto source = SocketCanReadingSource::from_descriptor(
      pair[0],
      SocketCanReadingSource::Options{.interface_name = "testcan0",
                                      .equipment = dauercollect::testing::sample_equipment(),
                                      .frames_per_batch = 4,
                                      .source_address_filter = std::uint8_t{0x00U}});

  const auto unknown = make_raw_can_frame(CAN_EFF_FLAG | 0x18FF0000U, {1, 2, 3, 4, 5, 6, 7, 8});
  const auto wrong_sa =
      make_raw_can_frame(CAN_EFF_FLAG | 0x0CF00421U, {0xFF, 0x7D, 0x96, 0xE0, 0x2E, 0, 0xFF, 0xFF});
  const auto valid =
      make_raw_can_frame(CAN_EFF_FLAG | 0x0CF00400U, {0xFF, 0x7D, 0x96, 0xE0, 0x2E, 0, 0xFF, 0xFF});

  // Send short payload, 11-bit standard, RTR, ERR, unknown PGNs, and wrong SA, then valid frames.
  const std::array<char, 4> short_payload{'a', 'b', 'c', 'd'};
  static_cast<void>(::send(pair[1], short_payload.data(), short_payload.size(), 0));
  const auto standard_frame = make_raw_can_frame(0x123U, {1, 2, 3, 4, 5, 6, 7, 8});
  const auto rtr_frame = make_raw_can_frame(CAN_EFF_FLAG | CAN_RTR_FLAG | 0x0CF00400U, {});
  const auto err_frame = make_raw_can_frame(CAN_EFF_FLAG | CAN_ERR_FLAG | 0x0CF00400U, {});
  static_cast<void>(::send(pair[1], &standard_frame, sizeof(standard_frame), 0));
  static_cast<void>(::send(pair[1], &rtr_frame, sizeof(rtr_frame), 0));
  static_cast<void>(::send(pair[1], &err_frame, sizeof(err_frame), 0));

  for (int index = 0; index < 32; ++index) {
    static_cast<void>(::send(pair[1], &unknown, sizeof(unknown), 0));
  }

  static_cast<void>(::send(pair[1], &wrong_sa, sizeof(wrong_sa), 0));
  static_cast<void>(::send(pair[1], &valid, sizeof(valid), 0));
  static_cast<void>(::send(pair[1], &valid, sizeof(valid), 0));
  ::close(pair[1]);

  source.sequences().observe(dauercollect::testing::sample_equipment(), 10U);
  const auto reading = source.next_reading();
  runner.expect(reading.has_value() && reading->sequence() == 11U,
                "ignored frames must not consume the batch budget and hide valid frames (N-03)");
  runner.expect(source.ignored_frames() == 37U,
                "short, standard, RTR, ERR, 32 unknown PGNs, and filtered SA must all be counted");
  runner.expect(source.has_pending_data(),
                "remaining buffered signals must report has_pending_data()");
  runner.expect(source.next_reading().has_value(), "second SPN of first frame");
  runner.expect(source.next_reading().has_value(), "first SPN of second frame");
  runner.expect(source.next_reading().has_value(), "second SPN of second frame");
  runner.expect(!source.has_pending_data(),
                "after draining buffer and socket, has_pending_data() returns false");
  runner.expect(!source.next_reading().has_value(),
                "empty socket must return nullopt without blocking");

  // Verify batch limit (`frames_per_batch = 1`): with 2 frames queued in the socket,
  // `has_pending_data()` remains true after consuming the first frame.
  std::array<int, 2> batch_pair{};
  if (::socketpair(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0, batch_pair.data()) == 0) {
    auto limited = SocketCanReadingSource::from_descriptor(
        batch_pair[0],
        SocketCanReadingSource::Options{.interface_name = "testcan0",
                                        .equipment = dauercollect::testing::sample_equipment(),
                                        .frames_per_batch = 1});
    static_cast<void>(::send(batch_pair[1], &valid, sizeof(valid), 0));
    static_cast<void>(::send(batch_pair[1], &valid, sizeof(valid), 0));
    ::close(batch_pair[1]);

    runner.expect(limited.next_reading().has_value(), "SPN 1 of frame 1");
    runner.expect(limited.next_reading().has_value(), "SPN 2 of frame 1");
    runner.expect(limited.has_pending_data(),
                  "hitting batch limit without EAGAIN must keep has_pending_data() == true (N-03)");
  }
}

#endif

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("broadcast identifier decodes to PGN", header_splits_a_broadcast_identifier);
  runner.run("addressed PGN separates destination",
             header_keeps_destination_out_of_an_addressed_pgn);
  runner.run("data page bit enters PGN", header_carries_the_data_page_bits);
  runner.run("frame decodes carried signals", frame_decodes_the_signals_it_carries);
  runner.run("signals preserve Source Address (N-09)", decoded_signals_preserve_source_address);
  runner.run("byte order is little-endian", byte_order_is_little_endian);
  runner.run("unavailable and error markers are not measurements",
             unavailable_and_error_markers_are_not_measurements);
  runner.run("unknown PGN is ignored", unknown_pgn_is_ignored_without_error);
  runner.run("short frame does not read past payload", short_frame_does_not_read_past_its_data);
  runner.run("simulated source is deterministic", simulated_source_is_deterministic);
  runner.run("simulated source never repeats timestamps when looping",
             simulated_source_never_repeats_a_timestamp_when_looping);
  runner.run("paced simulated source waits between frames", paced_source_waits_between_frames);
  runner.run("simulated source with no decodable frames terminates",
             simulated_source_with_no_decodable_frame_ends_instead_of_hanging);
#ifdef __linux__
  runner.run("SocketCAN builds CAN_RAW_FILTER only for supported PGNs (N-03)",
             socketcan_pgn_filters_match_only_supported_j1939_pgns);
  runner.run("SocketCAN rejects empty or >= 16-char interface name (N-09)",
             socketcan_rejects_empty_or_overlong_interface_name);
  runner.run("SocketCAN timestamps all signals at frame reception (N-02)",
             socketcan_assigns_reception_timestamp_to_all_signals_in_frame);
  runner.run("SocketCAN avoids starvation behind ignored traffic (N-03)",
             socketcan_does_not_starve_valid_frames_behind_ignored_traffic);
#endif

  return runner.report();
}
