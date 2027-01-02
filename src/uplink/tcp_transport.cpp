/// Responsibility: Implement bounded non-blocking POSIX TCP connection and deadline-driven
/// send/receive operations.
/// Role: specialist
/// Orchestrated by: uplink/mqtt_reading_publisher
/// Criticality: security, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section MQTT Contract

#include "tcp_transport.hpp"

#include "dauercollect/platform/posix_error.hpp"
#include "dauercollect/uplink/mqtt_codec.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <netdb.h>
#include <optional>
#include <poll.h>
#include <span>
#include <string>
#include <sys/socket.h>
#include <unistd.h>

namespace dauercollect::uplink::detail {
namespace {

/// Waits for socket readiness until `deadline`, returning raw `revents` so `connect()`
/// callers can inspect `SO_ERROR` on `POLLERR`.
[[nodiscard]] auto poll_until(int descriptor, short events, SteadyClock::time_point deadline)
    -> std::optional<short> {
  while (true) {
    const auto remaining =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - SteadyClock::now());

    if (remaining.count() <= 0) {
      return std::nullopt;
    }

    // Clamp to INT_MAX to avoid silent truncation on very large timeouts (N-09).
    const int timeout_ms = remaining.count() > static_cast<std::chrono::milliseconds::rep>(
                                                   std::numeric_limits<int>::max())
                               ? std::numeric_limits<int>::max()
                               : static_cast<int>(remaining.count());

    ::pollfd entry{};
    entry.fd = descriptor;
    entry.events = events;

    const int ready = ::poll(&entry, 1, timeout_ms);

    if (ready > 0) {
      return entry.revents;
    }

    if (ready == 0 || errno != EINTR) {
      return std::nullopt;
    }
  }
}

[[nodiscard]] auto wait_ready(int descriptor, short events, SteadyClock::time_point deadline)
    -> bool {
  const auto revents = poll_until(descriptor, events, deadline);
  return revents.has_value() && (*revents & (POLLERR | POLLHUP | POLLNVAL)) == 0;
}

/// Resolves the broker address, avoiding DNS lookup when `host` is already an IP literal (N-05).
[[nodiscard]] auto resolve_broker(const std::string& host, const std::string& port,
                                  ::addrinfo** results) -> int {
  ::addrinfo numeric_hints{};
  numeric_hints.ai_family = AF_UNSPEC;
  numeric_hints.ai_socktype = SOCK_STREAM;
  numeric_hints.ai_flags = AI_NUMERICHOST | AI_NUMERICSERV;

  const int numeric_lookup = ::getaddrinfo(host.c_str(), port.c_str(), &numeric_hints, results);

  if (numeric_lookup == 0 || numeric_lookup != EAI_NONAME) {
    return numeric_lookup;
  }

  ::addrinfo dns_hints{};
  dns_hints.ai_family = AF_UNSPEC;
  dns_hints.ai_socktype = SOCK_STREAM;
  dns_hints.ai_flags = AI_NUMERICSERV;

  return ::getaddrinfo(host.c_str(), port.c_str(), &dns_hints, results);
}

} // namespace

auto compute_candidate_deadline(SteadyClock::time_point now,
                                SteadyClock::time_point global_deadline,
                                std::size_t remaining_candidates) noexcept
    -> SteadyClock::time_point {
  if (remaining_candidates <= 1 || now >= global_deadline) {
    return global_deadline;
  }

  const auto remaining = global_deadline - now;
  const auto share = remaining / static_cast<SteadyClock::duration::rep>(remaining_candidates);
  return now + std::max(share, SteadyClock::duration{1});
}

auto connect_tcp(const std::string& host, std::uint16_t port,
                 SteadyClock::time_point global_deadline) -> TcpConnectResult {
  const auto port_text = std::to_string(port);

  ::addrinfo* results = nullptr;
  const int lookup = resolve_broker(host, port_text, &results);

  if (lookup != 0) {
    return TcpConnectResult{
        .descriptor = -1,
        .error =
            std::format("address resolution for '{}' failed: {}", host, ::gai_strerror(lookup)),
    };
  }

  std::size_t remaining_candidates = 0;

  for (const ::addrinfo* entry = results; entry != nullptr; entry = entry->ai_next) {
    ++remaining_candidates;
  }

  int connected = -1;
  int last_error_code = ETIMEDOUT;

  // Iterate over every address candidate while sharing the global timeout budget (N-04) so
  // an unreachable IPv6 route leaves budget for an IPv4 fallback.
  for (const ::addrinfo* candidate = results; candidate != nullptr;
       candidate = candidate->ai_next, --remaining_candidates) {
    const auto now = SteadyClock::now();

    if (now >= global_deadline) {
      last_error_code = ETIMEDOUT;
      break;
    }

    const auto per_candidate_deadline =
        compute_candidate_deadline(now, global_deadline, remaining_candidates);

    const int descriptor =
        ::socket(candidate->ai_family, candidate->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK,
                 candidate->ai_protocol);

    if (descriptor < 0) {
      last_error_code = errno;
      continue;
    }

    if (::connect(descriptor, candidate->ai_addr, candidate->ai_addrlen) == 0) {
      connected = descriptor;
      break;
    }

    if (errno == EINPROGRESS) {
      int socket_error = ETIMEDOUT;

      if (poll_until(descriptor, POLLOUT, per_candidate_deadline).has_value()) {
        ::socklen_t error_size = sizeof(socket_error);

        if (::getsockopt(descriptor, SOL_SOCKET, SO_ERROR, &socket_error, &error_size) != 0) {
          socket_error = errno;
        }
      }

      if (socket_error == 0) {
        connected = descriptor;
        break;
      }

      last_error_code = socket_error;
    } else {
      last_error_code = errno;
    }

    ::close(descriptor);
  }

  ::freeaddrinfo(results);

  if (connected < 0) {
    return TcpConnectResult{
        .descriptor = -1,
        .error = std::format("connection to {}:{} failed: {}", host, port,
                             std::strerror(last_error_code)),
    };
  }

  return TcpConnectResult{.descriptor = connected, .error = {}};
}

auto send_all(int descriptor, std::span<const std::uint8_t> data, SteadyClock::time_point deadline)
    -> bool {
  std::size_t sent = 0;

  while (sent < data.size()) {
    const auto remaining = data.subspan(sent);
    // MSG_NOSIGNAL prevents a broker-closed socket from killing the collector with SIGPIPE.
    const auto result = ::send(descriptor, remaining.data(), remaining.size(), MSG_NOSIGNAL);

    if (result > 0) {
      sent += static_cast<std::size_t>(result);
      continue;
    }

    if (result < 0 && errno == EINTR) {
      continue;
    }

    if (result < 0 && platform::is_would_block(errno)) {
      if (!wait_ready(descriptor, POLLOUT, deadline)) {
        return false;
      }

      continue;
    }

    return false;
  }

  return true;
}

auto receive_exactly(int descriptor, std::size_t count, SteadyClock::time_point deadline)
    -> std::optional<PacketBytes> {
  if (count > max_incoming_remaining_length) {
    return std::nullopt;
  }

  PacketBytes buffer(count);
  std::size_t received = 0;

  while (received < count) {
    if (!wait_ready(descriptor, POLLIN, deadline)) {
      return std::nullopt;
    }

    const std::span<std::uint8_t> remaining = std::span{buffer}.subspan(received);
    const auto result = ::recv(descriptor, remaining.data(), remaining.size(), 0);

    if (result > 0) {
      received += static_cast<std::size_t>(result);
      continue;
    }

    if (result < 0 && (errno == EINTR || platform::is_would_block(errno))) {
      continue;
    }

    // Zero means EOF (peer closed connection).
    return std::nullopt;
  }

  return buffer;
}

} // namespace dauercollect::uplink::detail
