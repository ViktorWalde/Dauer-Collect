/// Responsibility: Install async-signal-safe POSIX shutdown signal handlers (`SIGINT`,
/// `SIGTERM`, and ignored `SIGPIPE`) and expose a process-wide shutdown flag.
/// Role: specialist
/// Orchestrated by: apps/dauercollect
/// Criticality: availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Platform

#include "dauercollect/platform/signal_handling.hpp"

#include <csignal>

namespace dauercollect::platform {
namespace {

/// Volatile `sig_atomic_t` is the only type the standard guarantees is safe to write inside
/// a signal handler and read outside it. `std::atomic<bool>` would work in practice on
/// Linux, but only this type carries the formal guarantee.
///
/// It genuinely must be a namespace-scope static rather than a function-local static behind
/// an accessor: a function-local static requires a function call and guarded initialization,
/// neither of which is async-signal-safe. This is a legitimate exception to avoiding mutable
/// global variables.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
volatile std::sig_atomic_t shutdown_flag = 0;

extern "C" void handle_shutdown_signal(int /*signal_number*/) {
  shutdown_flag = 1;
}

} // namespace

auto install_shutdown_handlers() -> void {
  struct ::sigaction action{};
  action.sa_handler = &handle_shutdown_signal;
  ::sigemptyset(&action.sa_mask);

  // Deliberately omit SA_RESTART: a signal should interrupt blocking `poll` or `read` calls
  // so the main loop observes shutdown immediately instead of waiting for the next timeout.
  action.sa_flags = 0;

  ::sigaction(SIGINT, &action, nullptr);
  ::sigaction(SIGTERM, &action, nullptr);

  // Ignore SIGPIPE: uplink already uses MSG_NOSIGNAL, but a write to a closed socket along
  // any other path would otherwise terminate the process instead of returning a handleable
  // error.
  ::signal(SIGPIPE, SIG_IGN);
}

auto shutdown_requested() noexcept -> bool {
  return shutdown_flag != 0;
}

auto request_shutdown() noexcept -> void {
  shutdown_flag = 1;
}

} // namespace dauercollect::platform
