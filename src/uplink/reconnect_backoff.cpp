/// Responsibility: Implement exponential reconnect backoff with deterministic xorshift64 jitter.
/// Role: specialist
/// Orchestrated by: uplink/mqtt_reading_publisher
/// Criticality: availability [provisional]
/// Documented in: docs/engineering/03-failure-model.md, F-30 / N-08

#include "reconnect_backoff.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace dauercollect::uplink::detail {

auto next_reconnect_delay(const ReconnectBackoffConfig& config, std::size_t consecutive_failures,
                          std::uint64_t& jitter_state) noexcept -> std::chrono::milliseconds {
  if (config.base_delay.count() <= 0 || config.max_delay.count() <= 0) {
    return std::chrono::milliseconds{0};
  }

  auto delay = std::min(config.base_delay, config.max_delay);

  for (std::size_t step = 1; step < consecutive_failures; ++step) {
    if (delay >= config.max_delay / 2) {
      delay = config.max_delay;
      break;
    }

    delay *= 2;
  }

  const auto jitter_percent = std::min<std::uint8_t>(config.jitter_percent, 100U);

  if (jitter_percent == 0U || delay.count() <= 1) {
    return delay;
  }

  // Deterministic xorshift64 PRNG spreads fleet reconnects without depending on `<random>`.
  jitter_state ^= jitter_state >> 12U;
  jitter_state ^= jitter_state << 25U;
  jitter_state ^= jitter_state >> 27U;
  const std::uint64_t sample = jitter_state * 0x2545F4914F6CDD1DULL;

  const auto max_jitter = (delay.count() * static_cast<std::int64_t>(jitter_percent)) / 100;

  if (max_jitter <= 0) {
    return delay;
  }

  const auto reduction =
      static_cast<std::int64_t>(sample % (static_cast<std::uint64_t>(max_jitter) + 1U));
  return std::chrono::milliseconds{std::max<std::int64_t>(delay.count() - reduction, 1)};
}

} // namespace dauercollect::uplink::detail
