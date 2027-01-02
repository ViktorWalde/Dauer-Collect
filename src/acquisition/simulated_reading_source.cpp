/// Responsibility: Replay a fixed sequence of CAN frames into deterministic domain readings
/// with optional monotonic-clock pacing and looping for bench demos and testing.
/// Role: specialist
/// Orchestrated by: app/collector, apps/dauercollect
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Acquisition

#include "dauercollect/acquisition/simulated_reading_source.hpp"

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

namespace dauercollect::acquisition {

SimulatedReadingSource::SimulatedReadingSource(Options options) : options_{std::move(options)} {
  // A frame list where no frame yields a signal is indistinguishable from an empty list --
  // and with `repeat` enabled, scanning for the next signal would loop forever. Deciding
  // this once on construction ensures `next_reading` can never hang.
  const bool has_any_signal = std::ranges::any_of(
      options_.frames, [](const CanFrame& frame) { return !decode_frame(frame).empty(); });

  if (!has_any_signal) {
    exhausted_ = true;
    return;
  }

  release_at_ = std::chrono::steady_clock::now();
  current_signals_ = decode_frame(options_.frames.front());
}

auto SimulatedReadingSource::next_reading() -> std::optional<domain::Reading> {
  // A frame may yield zero signals (unsupported PGN or all fields marked unavailable).
  // Advancing in a loop instead of returning `nullopt` prevents such a frame from looking
  // like "end of source" and stalling subsequent frames.
  while (!exhausted_ && signal_index_ >= current_signals_.size()) {
    advance();
  }

  if (exhausted_) {
    return std::nullopt;
  }

  // Pacing applies per frame rather than per signal: a CAN frame arrives on the bus as a
  // unit with all of its SPNs at once. Spacing individual signals would fabricate a delay
  // that does not exist in the protocol.
  if (options_.paced && signal_index_ == 0 && std::chrono::steady_clock::now() < release_at_) {
    return std::nullopt;
  }

  const auto& signal = current_signals_[signal_index_];
  const auto timestamp = options_.start + (options_.step * static_cast<std::int64_t>(tick_));

  ++signal_index_;

  return domain::Reading{
      options_.equipment,
      signal.spn,
      signal.raw_value,
      timestamp,
      sequences_.next(options_.equipment),
  };
}

auto SimulatedReadingSource::sequences() noexcept -> domain::SequenceGenerator& {
  return sequences_;
}

auto SimulatedReadingSource::advance() -> void {
  ++frame_index_;
  ++tick_;

  if (frame_index_ >= options_.frames.size()) {
    if (!options_.repeat) {
      exhausted_ = true;
      return;
    }

    frame_index_ = 0;
  }

  signal_index_ = 0;
  release_at_ = std::chrono::steady_clock::now() + options_.step;
  current_signals_ = decode_frame(options_.frames[frame_index_]);
}

} // namespace dauercollect::acquisition
