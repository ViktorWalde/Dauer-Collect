#pragma once

/// Responsibility: Provide low-level POSIX durability primitives for the append-only journal
/// (exclusive sidecar lock, complete writes, directory/file fsync, tail truncation, and
/// exception-safe atomic replacement).
/// Role: specialist
/// Orchestrated by: queue/journal_reading_queue
/// Criticality: data, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Durable Queue

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string_view>

namespace dauercollect::queue::detail {

/// Acquires a non-blocking exclusive `flock` on `<journal_path>.lock` (D-09).
///
/// The lock lives on a sidecar file that is never renamed, preserving exclusivity across
/// compaction and releasing automatically on process exit or `SIGKILL`.
[[nodiscard]] auto acquire_journal_lock(const std::filesystem::path& journal_path) -> int;

/// Opens or creates the journal file in append mode (`O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC`).
[[nodiscard]] auto open_journal_file(const std::filesystem::path& journal_path) -> int;

/// Writes all bytes to `descriptor`, retrying on `EINTR`, or throws `std::runtime_error`.
auto write_all(int descriptor, std::string_view data, const std::filesystem::path& path) -> void;

/// Synchronizes `descriptor` to stable storage when `sync_on_write` is enabled.
auto sync_file(int descriptor, const std::filesystem::path& path, bool sync_on_write) -> void;

/// Synchronizes the parent directory so file creation or atomic rename survives power loss.
auto sync_directory(const std::filesystem::path& file_path) -> void;

/// Truncates the journal at `valid_offset`, optionally fsyncs, and repositions at EOF.
auto truncate_journal_tail(int descriptor, std::size_t valid_offset,
                           const std::filesystem::path& path, bool sync_on_write) -> void;

/// Writes a compacted replacement via a temporary file, atomically renames it into place,
/// and opens the new descriptor *before* returning so the caller never loses its old fd on error.
[[nodiscard]] auto
atomic_replace_journal(const std::filesystem::path& journal_path, bool sync_on_write,
                       const std::function<void(int, const std::filesystem::path&)>& write_body)
    -> int;

} // namespace dauercollect::queue::detail
