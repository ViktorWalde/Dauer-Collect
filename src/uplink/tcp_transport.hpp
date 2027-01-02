#pragma once

/// Responsibility: Provide bounded non-blocking POSIX TCP connection and stream I/O with
/// monotonic deadlines, numeric-IP fast path, and multi-candidate connect budget sharing.
/// Role: specialist
/// Orchestrated by: uplink/mqtt_reading_publisher
/// Criticality: security, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section MQTT Contract

#include "dauercollect/uplink/mqtt_codec.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace dauercollect::uplink::detail {

using SteadyClock = std::chrono::steady_clock;

/// Maximum incoming MQTT remaining-length body accepted by this publish-only client (N-01 /
/// RNF-51). Prevents a hostile peer from triggering OOM with a 5-byte varint header.
inline constexpr std::size_t max_incoming_remaining_length = 16;

struct TcpConnectResult final {
  int descriptor{-1};
  std::string error;
};

/// Computes the per-candidate deadline within `global_deadline` across `remaining_candidates`
/// address records (N-04).
[[nodiscard]] auto compute_candidate_deadline(SteadyClock::time_point now,
                                              SteadyClock::time_point global_deadline,
                                              std::size_t remaining_candidates) noexcept
    -> SteadyClock::time_point;

/// Opens a non-blocking TCP connection to `host:port` bounded by `global_deadline`.
[[nodiscard]] auto connect_tcp(const std::string& host, std::uint16_t port,
                               SteadyClock::time_point global_deadline) -> TcpConnectResult;

/// Sends all bytes in `data` using `MSG_NOSIGNAL` within `deadline`.
[[nodiscard]] auto send_all(int descriptor, std::span<const std::uint8_t> data,
                            SteadyClock::time_point deadline) -> bool;

/// Receives exactly `count` bytes (capped at `max_incoming_remaining_length`) within `deadline`.
[[nodiscard]] auto receive_exactly(int descriptor, std::size_t count,
                                   SteadyClock::time_point deadline) -> std::optional<PacketBytes>;

} // namespace dauercollect::uplink::detail
