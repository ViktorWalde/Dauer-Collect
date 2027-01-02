#pragma once

/// Responsibility: Compute exponential reconnect backoff delays with deterministic
/// xorshift64 jitter to prevent hot reconnect loops without `<random>` nondeterminism.
/// Role: specialist
/// Orchestrated by: uplink/mqtt_reading_publisher
/// Criticality: availability [provisional]
/// Documented in: docs/engineering/03-failure-model.md, F-30 / N-08

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace dauercollect::uplink::detail {

struct ReconnectBackoffConfig final {
  std::chrono::milliseconds base_delay{std::chrono::milliseconds{250}};
  std::chrono::milliseconds max_delay{std::chrono::seconds{30}};
  std::uint8_t jitter_percent{20};
};

/// Computes the next backoff interval for `consecutive_failures` (>= 1) and advances
/// `jitter_state` deterministically.
[[nodiscard]] auto next_reconnect_delay(const ReconnectBackoffConfig& config,
                                        std::size_t consecutive_failures,
                                        std::uint64_t& jitter_state) noexcept
    -> std::chrono::milliseconds;

} // namespace dauercollect::uplink::detail
