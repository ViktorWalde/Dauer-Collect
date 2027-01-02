/// Responsibility: Orchestrate non-blocking SocketCAN telemetry acquisition by coordinating
/// kernel socket I/O (`socketcan_io`), J1939 decoding (`j1939`), and per-equipment sequence
/// numbering.
/// Role: orchestrator
/// Orchestrated by: app/collector, apps/dauercollect
/// Criticality: data, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section J1939 Decoding

#include "dauercollect/acquisition/socketcan_reading_source.hpp"

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"
#include "socketcan_io.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <linux/can.h>
#include <optional>
#include <stdexcept>
#include <unistd.h>
#include <utility>
#include <vector>

namespace dauercollect::acquisition {

auto SocketCanReadingSource::build_pgn_filters(std::optional<std::uint8_t> source_address)
    -> std::vector<::can_filter> {
  return detail::build_pgn_filters(source_address);
}

SocketCanReadingSource::SocketCanReadingSource(Options options)
    : SocketCanReadingSource{
          detail::open_and_bind_socket(options.interface_name, options.source_address_filter),
          std::move(options)} {}

SocketCanReadingSource::SocketCanReadingSource(int descriptor, Options options)
    : options_{std::move(options)}, descriptor_{descriptor} {
  if (descriptor_ < 0) {
    throw std::invalid_argument{"invalid CAN socket descriptor"};
  }

  detail::enable_kernel_timestamps(descriptor_);
}

auto SocketCanReadingSource::from_descriptor(int descriptor, Options options)
    -> SocketCanReadingSource {
  return SocketCanReadingSource{descriptor, std::move(options)};
}

SocketCanReadingSource::~SocketCanReadingSource() {
  if (descriptor_ >= 0) {
    ::close(descriptor_);
  }
}

auto SocketCanReadingSource::next_reading() -> std::optional<domain::Reading> {
  if (ready_.empty()) {
    fill_buffer();
  }

  if (ready_.empty()) {
    return std::nullopt;
  }

  const auto entry = ready_.front();
  ready_.pop_front();

  // Preserve the frame's reception timestamp (`SCM_TIMESTAMPNS` or arrival time) instead of
  // calling `now()` interleaved with synchronous `fsync()` writes (N-02).
  return domain::Reading{
      options_.equipment,
      entry.signal.spn,
      entry.signal.raw_value,
      entry.timestamp,
      sequences_.next(options_.equipment),
  };
}

auto SocketCanReadingSource::has_pending_data() const noexcept -> bool {
  return !ready_.empty() || socket_has_pending_;
}

auto SocketCanReadingSource::sequences() noexcept -> domain::SequenceGenerator& {
  return sequences_;
}

auto SocketCanReadingSource::ignored_frames() const noexcept -> std::size_t {
  return ignored_frames_;
}

auto SocketCanReadingSource::fill_buffer() -> void {
  // Separate decoded-frame budget from ignored-frame cap so a burst of ignored frames cannot
  // exhaust the batch with an empty queue and trigger an idle sleep (N-03).
  const std::size_t max_decoded_frames = std::max<std::size_t>(options_.frames_per_batch, 1U);
  const std::size_t max_ignored_frames =
      std::max<std::size_t>(max_decoded_frames * 8U, std::size_t{512});

  std::size_t decoded_frames = 0;
  std::size_t ignored_in_batch = 0;
  socket_has_pending_ = false;

  while (decoded_frames < max_decoded_frames && ignored_in_batch < max_ignored_frames) {
    const auto result = detail::receive_can_frame(descriptor_, options_.interface_name);

    if (result.status == detail::ReceiveStatus::WouldBlock) {
      return;
    }

    if (result.status == detail::ReceiveStatus::Ignored || !result.received.has_value()) {
      ++ignored_frames_;
      ++ignored_in_batch;
      continue;
    }

    const auto& received = *result.received;

    if (options_.source_address_filter.has_value() &&
        decode_header(received.frame.identifier).source_address !=
            *options_.source_address_filter) {
      ++ignored_frames_;
      ++ignored_in_batch;
      continue;
    }

    const auto signals = decode_frame(received.frame);

    if (signals.empty()) {
      ++ignored_frames_;
      ++ignored_in_batch;
      continue;
    }

    // All SPNs extracted from the same 8-byte CAN frame share the exact reception timestamp.
    for (const auto& signal : signals) {
      ready_.push_back(TimestampedSignal{.signal = signal, .timestamp = received.received_at});
    }

    ++decoded_frames;
  }

  // Loop ended due to batch cap rather than `EAGAIN`: more frames may still be queued.
  socket_has_pending_ = true;
}

} // namespace dauercollect::acquisition
