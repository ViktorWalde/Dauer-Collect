#pragma once

/// Responsibility: Orchestrate non-blocking SocketCAN telemetry acquisition by coordinating
/// kernel socket I/O (`socketcan_io`), J1939 decoding (`j1939`), and per-equipment sequence
/// numbering.
/// Role: orchestrator
/// Orchestrated by: app/collector, apps/dauercollect
/// Criticality: data, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section J1939 Decoding

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"
#include "dauercollect/domain/timestamp.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <linux/can.h>
#include <optional>
#include <string>
#include <vector>

namespace dauercollect::acquisition {

/// SocketCAN (`AF_CAN` / `CAN_RAW`) acquisition adapter.
///
/// Reads raw CAN frames and decodes them with `j1939.hpp` instead of using the kernel's
/// `can-j1939` stack. The trade-off is deliberate: the kernel stack handles multi-frame
/// transport and addressing, which this collector does not need for 8-byte broadcast PGNs,
/// while obscuring the core domain mechanics we want explicit and testable -- how a 29-bit
/// identifier maps to a PGN and how SPNs are extracted from payload bytes.
///
/// The socket is always non-blocking: the port promises "the next reading, *if any*", and a
/// blocking read would prevent the loop from draining the queue while the bus is silent.
class SocketCanReadingSource final : public ReadingSource {
public:
  struct Options final {
    /// CAN network interface (`can0` in the field, `vcan0` on the bench).
    std::string interface_name;

    /// Equipment to which readings from this bus belong.
    domain::Equipment equipment;

    /// Maximum decoded frames read from the socket per internal buffer refill.
    /// Bounds time spent on acquisition within a single cycle.
    std::size_t frames_per_batch{64};

    /// When set, accepts only frames originating from this J1939 Source Address (SA).
    std::optional<std::uint8_t> source_address_filter{std::nullopt};
  };

  /// Opens, configures `CAN_RAW_FILTER` and `SO_TIMESTAMPNS`, and binds the socket.
  ///
  /// Throws `std::invalid_argument` if `interface_name` is empty or exceeds `IFNAMSIZ - 1`
  /// (N-09), and `std::runtime_error` if socket creation or interface binding fails.
  explicit SocketCanReadingSource(Options options);

  /// Takes ownership of an already-open non-blocking socket descriptor (e.g., a `socketpair`
  /// in deterministic tests or an inherited socket). Enables `SO_TIMESTAMPNS` when supported
  /// by the kernel.
  [[nodiscard]] static auto from_descriptor(int descriptor, Options options)
      -> SocketCanReadingSource;

  /// Builds `CAN_RAW_FILTER` rules matching all supported PGNs.
  [[nodiscard]] static auto
  build_pgn_filters(std::optional<std::uint8_t> source_address = std::nullopt)
      -> std::vector<::can_filter>;

  SocketCanReadingSource(const SocketCanReadingSource&) = delete;
  SocketCanReadingSource(SocketCanReadingSource&&) = delete;
  auto operator=(const SocketCanReadingSource&) -> SocketCanReadingSource& = delete;
  auto operator=(SocketCanReadingSource&&) -> SocketCanReadingSource& = delete;
  ~SocketCanReadingSource() override;

  [[nodiscard]] auto next_reading() -> std::optional<domain::Reading> override;
  [[nodiscard]] auto has_pending_data() const noexcept -> bool override;

  /// Sequence generator in use, exposed to seed watermarks recovered from the durable queue.
  [[nodiscard]] auto sequences() noexcept -> domain::SequenceGenerator&;

  /// Number of read frames whose PGN is unsupported or rejected by the source-address filter.
  [[nodiscard]] auto ignored_frames() const noexcept -> std::size_t;

private:
  struct TimestampedSignal final {
    DecodedSignal signal;
    domain::Timestamp timestamp;
  };

  SocketCanReadingSource(int descriptor, Options options);

  auto fill_buffer() -> void;

  Options options_;
  int descriptor_{-1};
  domain::SequenceGenerator sequences_;
  std::deque<TimestampedSignal> ready_;
  std::size_t ignored_frames_{0};
  bool socket_has_pending_{false};
};

} // namespace dauercollect::acquisition
