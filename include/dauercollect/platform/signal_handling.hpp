#pragma once

/// Responsibility: Install async-signal-safe POSIX shutdown signal handlers (`SIGINT`,
/// `SIGTERM`, and ignored `SIGPIPE`) and expose a process-wide shutdown flag.
/// Role: specialist
/// Orchestrated by: apps/dauercollect
/// Criticality: availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Platform

namespace dauercollect::platform {

/// Installs `SIGINT` and `SIGTERM` handlers for graceful shutdown.
///
/// The handler does nothing beyond setting a flag. That is the only safe action inside a
/// signal handler: allocating memory, writing to streams, or writing files from a handler
/// can interrupt `malloc` mid-operation and deadlock the process. Actual shutdown happens in
/// the main loop, which polls `shutdown_requested()` between cycles and exits with the queue
/// in a consistent state.
auto install_shutdown_handlers() -> void;

/// Returns true after the process receives `SIGINT` or `SIGTERM` (or `request_shutdown()`).
[[nodiscard]] auto shutdown_requested() noexcept -> bool;

/// Requests shutdown without sending a signal (used by tests and fatal loop errors).
auto request_shutdown() noexcept -> void;

} // namespace dauercollect::platform
