/// Responsibility: Implement Linux SocketCAN kernel filtering, socket binding, and
/// kernel-timestamped `recvmsg()` frame reading.
/// Role: specialist
/// Orchestrated by: acquisition/socketcan_reading_source
/// Criticality: data, security, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section J1939 Decoding

#include "socketcan_io.hpp"

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/domain/timestamp.hpp"
#include "dauercollect/platform/posix_error.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <format>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace dauercollect::acquisition::detail {
namespace {

constexpr std::uint32_t pdu2_pgn_threshold = 0xF000U;
constexpr std::uint32_t pdu2_pgn_mask = 0x3FFFFU << 8U;
constexpr std::uint32_t pdu1_pgn_mask = 0x3FF00U << 8U;
constexpr std::uint32_t source_address_mask = 0xFFU;
constexpr long nanoseconds_per_second = 1'000'000'000L;

/// Converts a raw kernel `can_frame` into a J1939 29-bit `CanFrame`, rejecting standard
/// 11-bit, error, and RTR frames.
[[nodiscard]] auto to_can_frame(const ::can_frame& raw) noexcept -> std::optional<CanFrame> {
  if ((raw.can_id & CAN_EFF_FLAG) == 0U || (raw.can_id & CAN_ERR_FLAG) != 0U ||
      (raw.can_id & CAN_RTR_FLAG) != 0U) {
    return std::nullopt;
  }

  CanFrame frame;
  frame.identifier = raw.can_id & CAN_EFF_MASK;
  // The kernel exposes payload length via an anonymous union (`len` / `can_dlc`).
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
  frame.length = std::min<std::size_t>(raw.can_dlc, frame.data.size());
  std::copy_n(std::begin(raw.data), frame.length, frame.data.begin());

  return frame;
}

[[nodiscard]] auto timespec_to_timestamp(const ::timespec& ts) noexcept
    -> std::optional<domain::Timestamp> {
  if (ts.tv_nsec < 0 || ts.tv_nsec >= nanoseconds_per_second) {
    return std::nullopt;
  }

  constexpr auto earliest = std::chrono::ceil<std::chrono::seconds>(domain::Timestamp::min());
  constexpr auto latest = std::chrono::floor<std::chrono::seconds>(domain::Timestamp::max());
  const auto whole_seconds = std::chrono::sys_seconds{std::chrono::seconds{ts.tv_sec}};

  if (whole_seconds < earliest || whole_seconds >= latest) {
    return std::nullopt;
  }

  const auto since_epoch = std::chrono::seconds{ts.tv_sec} + std::chrono::nanoseconds{ts.tv_nsec};
  return domain::Timestamp{std::chrono::duration_cast<domain::Timestamp::duration>(since_epoch)};
}

/// Extracts the kernel reception timestamp from `SCM_TIMESTAMPNS` ancillary data, if present.
[[nodiscard]] auto extract_kernel_timestamp(::msghdr& message) noexcept
    -> std::optional<domain::Timestamp> {
  // Libc `CMSG_*` macros rely on C-style casts and pointer arithmetic; isolate them here.
  // NOLINTBEGIN(cppcoreguidelines-pro-type-cstyle-cast,cppcoreguidelines-pro-bounds-pointer-arithmetic)
  for (::cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr;
       header = CMSG_NXTHDR(&message, header)) {
    if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_TIMESTAMPNS &&
        header->cmsg_len >= CMSG_LEN(sizeof(::timespec))) {
      ::timespec ts{};
      std::memcpy(&ts, CMSG_DATA(header), sizeof(ts));
      return timespec_to_timestamp(ts);
    }
  }
  // NOLINTEND(cppcoreguidelines-pro-type-cstyle-cast,cppcoreguidelines-pro-bounds-pointer-arithmetic)

  return std::nullopt;
}

} // namespace

auto build_pgn_filters(std::optional<std::uint8_t> source_address) -> std::vector<::can_filter> {
  const auto pgns = supported_pgns();
  std::vector<::can_filter> filters;
  filters.reserve(pgns.size());

  for (const auto& definition : pgns) {
    const std::uint32_t pgn = definition.parameter_group_number;
    const bool is_pdu2 = (pgn & 0xFF00U) >= pdu2_pgn_threshold;

    ::can_filter filter{};
    filter.can_id = CAN_EFF_FLAG | (pgn << 8U);
    filter.can_mask = CAN_EFF_FLAG | CAN_RTR_FLAG | (is_pdu2 ? pdu2_pgn_mask : pdu1_pgn_mask);

    if (source_address.has_value()) {
      filter.can_id |= *source_address;
      filter.can_mask |= source_address_mask;
    }

    filters.push_back(filter);
  }

  return filters;
}

auto enable_kernel_timestamps(int descriptor) noexcept -> void {
  const int enabled = 1;
  static_cast<void>(
      ::setsockopt(descriptor, SOL_SOCKET, SO_TIMESTAMPNS, &enabled, sizeof(enabled)));
}

auto open_and_bind_socket(std::string_view interface_name,
                          std::optional<std::uint8_t> source_address_filter) -> int {
  // Reject names that would be silently truncated by `ifreq.ifr_name` (N-09).
  if (interface_name.empty() || interface_name.size() >= IFNAMSIZ) {
    throw std::invalid_argument{
        std::format("invalid CAN interface name '{}': must be 1 to {} characters", interface_name,
                    IFNAMSIZ - 1)};
  }

  const int descriptor = ::socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);

  if (descriptor < 0) {
    throw std::runtime_error{platform::format_posix_error("socket(PF_CAN)", interface_name, errno)};
  }

  // Install kernel filters before `bind()` so unsupported PGNs never flood the socket
  // receive buffer or starve valid frames (N-03).
  const auto filters = build_pgn_filters(source_address_filter);

  if (!filters.empty() &&
      ::setsockopt(descriptor, SOL_CAN_RAW, CAN_RAW_FILTER, filters.data(),
                   static_cast<::socklen_t>(filters.size() * sizeof(::can_filter))) < 0) {
    const auto message =
        platform::format_posix_error("setsockopt(CAN_RAW_FILTER)", interface_name, errno);
    ::close(descriptor);
    throw std::runtime_error{message};
  }

  enable_kernel_timestamps(descriptor);

  ::ifreq request{};
  static_cast<void>(interface_name.copy(request.ifr_name, sizeof(request.ifr_name) - 1));

  if (::ioctl(descriptor, SIOCGIFINDEX, &request) < 0) {
    const auto message = platform::format_posix_error("ioctl(SIOCGIFINDEX)", interface_name, errno);
    ::close(descriptor);
    throw std::runtime_error{message};
  }

  ::sockaddr_can address{};
  address.can_family = AF_CAN;
  address.can_ifindex = request.ifr_ifindex;

  // POSIX `bind()` requires casting the family-specific address struct to `sockaddr`.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  const auto* const generic_address = reinterpret_cast<const ::sockaddr*>(&address);

  if (::bind(descriptor, generic_address, sizeof(address)) < 0) {
    const auto message = platform::format_posix_error("bind", interface_name, errno);
    ::close(descriptor);
    throw std::runtime_error{message};
  }

  return descriptor;
}

auto receive_can_frame(int descriptor, std::string_view interface_name) -> ReceiveResult {
  while (true) {
    ::can_frame raw{};
    ::iovec io_vector{};
    io_vector.iov_base = &raw;
    io_vector.iov_len = sizeof(raw);

    alignas(::cmsghdr) std::array<char, CMSG_SPACE(sizeof(::timespec))> control{};

    ::msghdr message{};
    message.msg_iov = &io_vector;
    message.msg_iovlen = 1;
    message.msg_control = control.data();
    message.msg_controllen = control.size();

    const auto result = ::recvmsg(descriptor, &message, 0);

    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }

      if (platform::is_would_block(errno)) {
        return ReceiveResult{.status = ReceiveStatus::WouldBlock, .received = std::nullopt};
      }

      throw std::runtime_error{platform::format_posix_error("recvmsg", interface_name, errno)};
    }

    if (static_cast<std::size_t>(result) < sizeof(raw)) {
      return ReceiveResult{.status = ReceiveStatus::Ignored, .received = std::nullopt};
    }

    const auto frame = to_can_frame(raw);

    if (!frame.has_value()) {
      return ReceiveResult{.status = ReceiveStatus::Ignored, .received = std::nullopt};
    }

    const auto received_at =
        extract_kernel_timestamp(message).value_or(std::chrono::system_clock::now());

    return ReceiveResult{
        .status = ReceiveStatus::Frame,
        .received = ReceivedCanFrame{.frame = *frame, .received_at = received_at},
    };
  }
}

} // namespace dauercollect::acquisition::detail
