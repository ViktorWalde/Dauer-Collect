#pragma once

/// Responsibility: Encapsulate Linux SocketCAN kernel plumbing (`CAN_RAW_FILTER`, non-blocking
/// socket open/bind, `SO_TIMESTAMPNS`, and `recvmsg()` + `SCM_TIMESTAMPNS` frame extraction).
/// Role: specialist
/// Orchestrated by: acquisition/socketcan_reading_source
/// Criticality: data, security, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section J1939 Decoding

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/domain/timestamp.hpp"

#include <cstdint>
#include <linux/can.h>
#include <optional>
#include <string_view>
#include <vector>

namespace dauercollect::acquisition::detail {

struct ReceivedCanFrame final {
  CanFrame frame;
  domain::Timestamp received_at;
};

enum class ReceiveStatus : std::uint8_t {
  Frame,
  WouldBlock,
  Ignored,
};

struct ReceiveResult final {
  ReceiveStatus status{ReceiveStatus::WouldBlock};
  std::optional<ReceivedCanFrame> received;
};

/// Builds `CAN_RAW_FILTER` entries for all supported J1939 PGNs (N-03).
[[nodiscard]] auto build_pgn_filters(std::optional<std::uint8_t> source_address)
    -> std::vector<::can_filter>;

/// Enables `SO_TIMESTAMPNS` ancillary timestamps when supported by the kernel.
auto enable_kernel_timestamps(int descriptor) noexcept -> void;

/// Validates `interface_name`, opens a non-blocking `PF_CAN`/`CAN_RAW` socket, installs
/// `CAN_RAW_FILTER` and `SO_TIMESTAMPNS`, and binds to the interface.
[[nodiscard]] auto open_and_bind_socket(std::string_view interface_name,
                                        std::optional<std::uint8_t> source_address_filter) -> int;

/// Reads a single frame via `recvmsg()`, capturing its kernel reception timestamp (or falling
/// back to `system_clock::now()` at arrival) and filtering out non-extended/RTR/error frames.
[[nodiscard]] auto receive_can_frame(int descriptor, std::string_view interface_name)
    -> ReceiveResult;

} // namespace dauercollect::acquisition::detail
