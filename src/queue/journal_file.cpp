/// Responsibility: Implement POSIX file locking, durable writes, directory fsync, tail
/// truncation, and atomic journal replacement.
/// Role: specialist
/// Orchestrated by: queue/journal_reading_queue
/// Criticality: data, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Durable Queue

#include "journal_file.hpp"

#include "dauercollect/platform/posix_error.hpp"

#include <cerrno>
#include <cstddef>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/file.h>
#include <system_error>
#include <unistd.h>

namespace dauercollect::queue::detail {
namespace {

[[nodiscard]] auto describe_error(std::string_view action, const std::filesystem::path& path,
                                  int error_code) -> std::string {
  return platform::format_posix_error(action, path.string(), error_code);
}

} // namespace

auto acquire_journal_lock(const std::filesystem::path& journal_path) -> int {
  const auto lock_path = std::filesystem::path{journal_path}.concat(".lock");
  const int lock_fd = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);

  if (lock_fd < 0) {
    throw std::runtime_error{describe_error("journal lock open", lock_path, errno)};
  }

  while (::flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
    if (errno == EINTR) {
      continue;
    }

    const int saved_errno = errno;
    ::close(lock_fd);

    if (platform::is_would_block(saved_errno)) {
      throw std::runtime_error{
          std::format("journal '{}' is already in use by another instance", journal_path.string())};
    }

    throw std::runtime_error{describe_error("journal flock", lock_path, saved_errno)};
  }

  return lock_fd;
}

auto open_journal_file(const std::filesystem::path& journal_path) -> int {
  const int descriptor =
      ::open(journal_path.c_str(), O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0644);

  if (descriptor < 0) {
    throw std::runtime_error{describe_error("journal open", journal_path, errno)};
  }

  return descriptor;
}

auto write_all(int descriptor, std::string_view data, const std::filesystem::path& path) -> void {
  std::size_t written = 0;

  while (written < data.size()) {
    const auto remaining = data.substr(written);
    const auto result = ::write(descriptor, remaining.data(), remaining.size());

    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }

      throw std::runtime_error{describe_error("write", path, errno)};
    }

    written += static_cast<std::size_t>(result);
  }
}

auto sync_file(int descriptor, const std::filesystem::path& path, bool sync_on_write) -> void {
  if (sync_on_write && ::fsync(descriptor) != 0) {
    throw std::runtime_error{describe_error("journal fsync", path, errno)};
  }
}

auto sync_directory(const std::filesystem::path& file_path) -> void {
  const auto directory =
      file_path.parent_path().empty() ? std::filesystem::path{"."} : file_path.parent_path();
  const int descriptor = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);

  if (descriptor < 0) {
    throw std::runtime_error{describe_error("directory open", directory, errno)};
  }

  const int result = ::fsync(descriptor);
  const int saved_errno = errno;
  ::close(descriptor);

  if (result != 0) {
    throw std::runtime_error{describe_error("directory fsync", directory, saved_errno)};
  }
}

auto truncate_journal_tail(int descriptor, std::size_t valid_offset,
                           const std::filesystem::path& path, bool sync_on_write) -> void {
  if (::ftruncate(descriptor, static_cast<::off_t>(valid_offset)) != 0) {
    throw std::runtime_error{describe_error("journal ftruncate", path, errno)};
  }

  sync_file(descriptor, path, sync_on_write);

  if (::lseek(descriptor, 0, SEEK_END) < 0) {
    throw std::runtime_error{describe_error("journal lseek", path, errno)};
  }
}

auto atomic_replace_journal(
    const std::filesystem::path& journal_path, bool sync_on_write,
    const std::function<void(int, const std::filesystem::path&)>& write_body) -> int {
  const auto temporary_path = std::filesystem::path{journal_path}.concat(".compact");
  const int temporary_descriptor =
      ::open(temporary_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);

  if (temporary_descriptor < 0) {
    throw std::runtime_error{describe_error("temporary journal open", temporary_path, errno)};
  }

  try {
    write_body(temporary_descriptor, temporary_path);
    sync_file(temporary_descriptor, temporary_path, sync_on_write);
  } catch (...) {
    ::close(temporary_descriptor);
    std::error_code remove_error;
    std::filesystem::remove(temporary_path, remove_error);
    throw;
  }

  ::close(temporary_descriptor);

  std::error_code error;
  std::filesystem::rename(temporary_path, journal_path, error);

  if (error) {
    std::error_code remove_error;
    std::filesystem::remove(temporary_path, remove_error);
    throw std::runtime_error{
        std::format("journal rename failed on '{}': {}", journal_path.string(), error.message())};
  }

  if (sync_on_write) {
    sync_directory(journal_path);
  }

  // Open the new descriptor before the caller closes the old one (N-07) so a reopen
  // failure never leaves the queue in a closed zombie state.
  const int reopened = ::open(journal_path.c_str(), O_RDWR | O_APPEND | O_CLOEXEC, 0644);

  if (reopened < 0) {
    throw std::runtime_error{describe_error("journal reopen", journal_path, errno)};
  }

  return reopened;
}

} // namespace dauercollect::queue::detail
