#pragma once

/// Responsibility: Replay a fixed sequence of CAN frames into deterministic domain readings
/// with optional monotonic-clock pacing and looping for bench demos and testing.
/// Role: specialist
/// Orchestrated by: app/collector, apps/dauercollect
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Acquisition

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"
#include "dauercollect/domain/timestamp.hpp"

#include <chrono>
#include <cstddef>
#include <optional>
#include <vector>

namespace dauercollect::acquisition {

/// Source that replays a fixed list of CAN frames without any physical bus.
///
/// Allows exercising the entire collector -- decoding, queueing, uplink, restart --
/// deterministically and without hardware. There is no internal wall clock or randomness:
/// each reading's timestamp comes from a fixed step from a given start instant rather than
/// `now()`. A test relying on the host clock would flake occasionally, and flaky tests teach
/// people to ignore failures.
///
/// On reaching the end of the list, either wraps back to the beginning (`repeat`) or returns
/// `std::nullopt` forever, which is how the port signals "nothing available right now".
class SimulatedReadingSource final : public ReadingSource {
public:
  struct Options final {
    /// Equipment to which every produced reading belongs.
    domain::Equipment equipment;

    /// CAN frames to replay in order.
    std::vector<CanFrame> frames;

    /// Timestamp of the first reading.
    domain::Timestamp start;

    /// Interval between consecutive frames.
    std::chrono::milliseconds step{100};

    /// Wrap back to the start after reaching the end of `frames`.
    bool repeat{false};

    /// Pace frame delivery at the `step` cadence measured on the monotonic clock.
    ///
    /// Disabled in tests: with pacing enabled, output depends on host scheduling latency
    /// between calls, causing intermittent failures under load. Enabled in the demo binary,
    /// because an unpaced source produces faster than uplink drains and the backlog never
    /// reaches zero -- the opposite of a real CAN bus.
    ///
    /// Pacing uses `steady_clock`, never `system_clock`: an NTP or timezone jump must not
    /// accelerate or freeze acquisition. Reading timestamps still come from `start` and
    /// `step`, representing data time rather than wall execution time.
    bool paced{false};
  };

  explicit SimulatedReadingSource(Options options);

  [[nodiscard]] auto next_reading() -> std::optional<domain::Reading> override;

  /// Sequence generator used for produced readings, exposed for durable queue watermark
  /// replay.
  [[nodiscard]] auto sequences() noexcept -> domain::SequenceGenerator&;

private:
  auto advance() -> void;

  Options options_;
  domain::SequenceGenerator sequences_;

  /// Current frame index within `options_.frames`.
  std::size_t frame_index_{0};

  /// Total frames emitted since startup, never reset on wrap-around.
  ///
  /// Deliberately separate from `frame_index_`: when `repeat` is enabled, computing
  /// timestamps from `frame_index_` would repeat timestamps on the second pass and publish
  /// fresh readings with stale timestamps.
  std::size_t tick_{0};

  /// Current signal index within the frame: a J1939 frame carries multiple SPNs, and the
  /// port yields one reading at a time.
  std::size_t signal_index_{0};

  std::vector<DecodedSignal> current_signals_;

  /// Earliest monotonic instant at which the current frame may be released when paced.
  std::chrono::steady_clock::time_point release_at_;

  bool exhausted_{false};
};

} // namespace dauercollect::acquisition
