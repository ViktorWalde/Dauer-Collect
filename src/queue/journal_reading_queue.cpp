/// Responsibility: Orchestrate the durable append-only reading queue by coordinating
/// wire-format encoding/decoding (`journal_format`) and POSIX durability primitives
/// (`journal_file`).
/// Role: orchestrator
/// Orchestrated by: app/collector, apps/dauercollect
/// Criticality: data, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Durable Queue

#include "dauercollect/queue/journal_reading_queue.hpp"

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/platform/posix_error.hpp"
#include "dauercollect/serialization/reading_json.hpp"
#include "journal_file.hpp"
#include "journal_format.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <vector>

namespace dauercollect::queue {
namespace {

constexpr std::size_t read_buffer_size = std::size_t{64} * 1024;

} // namespace

JournalReadingQueue::JournalReadingQueue(Options options)
    : options_{std::move(options)}, lock_descriptor_{detail::acquire_journal_lock(options_.path)} {
  try {
    descriptor_ = detail::open_journal_file(options_.path);

    // A newly created file entry lives in the directory cache until fsynced. Syncing the
    // parent directory on open guarantees the filename itself survives power loss after the
    // first accepted `push`.
    if (options_.sync_on_write) {
      detail::sync_directory(options_.path);
    }

    replay();
  } catch (...) {
    if (descriptor_ >= 0) {
      ::close(descriptor_);
      descriptor_ = -1;
    }

    ::close(lock_descriptor_);
    lock_descriptor_ = -1;
    throw;
  }
}

JournalReadingQueue::~JournalReadingQueue() {
  if (descriptor_ >= 0) {
    ::close(descriptor_);
  }

  if (lock_descriptor_ >= 0) {
    ::close(lock_descriptor_);
  }
}

auto JournalReadingQueue::append_line(char marker, std::string_view payload) const -> void {
  const std::string line =
      marker == detail::push_marker ? detail::format_push_line(payload) : detail::format_ack_line();

  detail::write_all(descriptor_, line, options_.path);
  detail::sync_file(descriptor_, options_.path, options_.sync_on_write);
}

auto JournalReadingQueue::record_sequence(const domain::Equipment& equipment,
                                          domain::Reading::Sequence sequence) -> void {
  auto& highest = last_sequences_[equipment];
  highest = std::max(highest, sequence);
}

auto JournalReadingQueue::push(domain::Reading reading) -> void {
  // Persist to disk before accepting in memory so a write/fsync failure never leaves a
  // reading falsely accepted in RAM.
  append_line(detail::push_marker, serialization::to_journal_record(reading));
  record_sequence(reading.equipment(), reading.sequence());
  pending_.push_back(std::move(reading));
}

auto JournalReadingQueue::peek() const -> std::optional<domain::Reading> {
  if (pending_.empty()) {
    return std::nullopt;
  }

  return pending_.front();
}

auto JournalReadingQueue::ack(const domain::Reading& reading) -> void {
  // Only acknowledge the front element and only if it matches `reading`, preventing
  // out-of-order acknowledgements from silently dropping an accepted reading.
  if (pending_.empty() || !(pending_.front() == reading)) {
    return;
  }

  append_line(detail::ack_marker, {});
  pending_.pop_front();
  ++acks_since_compaction_;

  if (acks_since_compaction_ >= options_.compaction_threshold) {
    compact();
  }
}

auto JournalReadingQueue::depth() const noexcept -> std::size_t {
  return pending_.size();
}

auto JournalReadingQueue::recovered() const -> std::vector<domain::Reading> {
  return {pending_.begin(), pending_.end()};
}

auto JournalReadingQueue::last_sequences() const
    -> const std::map<domain::Equipment, domain::Reading::Sequence>& {
  return last_sequences_;
}

auto JournalReadingQueue::discarded_on_open() const noexcept -> std::size_t {
  return discarded_on_open_;
}

auto JournalReadingQueue::replay() -> void {
  if (::lseek(descriptor_, 0, SEEK_SET) < 0) {
    throw std::runtime_error{
        platform::format_posix_error("journal lseek", options_.path.string(), errno)};
  }

  std::string pending_text;
  std::array<char, read_buffer_size> buffer{};
  std::size_t valid_offset = 0;
  std::size_t acks_replayed = 0;
  bool stop_replay = false;

  while (!stop_replay) {
    const auto result = ::read(descriptor_, buffer.data(), buffer.size());

    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }

      throw std::runtime_error{
          platform::format_posix_error("journal read", options_.path.string(), errno)};
    }

    if (result == 0) {
      break;
    }

    pending_text.append(buffer.data(), static_cast<std::size_t>(result));

    std::size_t line_start = 0;

    while (true) {
      const auto newline = pending_text.find('\n', line_start);

      if (newline == std::string::npos) {
        break;
      }

      const std::size_t line_length = newline - line_start;

      if (line_length > detail::max_journal_line_length) {
        stop_replay = true;
        break;
      }

      const std::string_view line = std::string_view{pending_text}.substr(line_start, line_length);

      if (line.size() == 1 && line[0] == detail::ack_marker) {
        if (pending_.empty()) {
          stop_replay = true;
          break;
        }

        pending_.pop_front();
        ++acks_replayed;
      } else if (!line.empty() && line[0] == detail::sequence_marker) {
        auto watermark = detail::parse_sequence_line(line);

        if (!watermark.has_value()) {
          stop_replay = true;
          break;
        }

        record_sequence(watermark->first, watermark->second);
      } else {
        auto reading = detail::parse_push_line(line);

        if (!reading.has_value()) {
          stop_replay = true;
          break;
        }

        record_sequence(reading->equipment(), reading->sequence());
        pending_.push_back(*std::move(reading));
      }

      line_start = newline + 1;
      valid_offset += line.size() + 1;
    }

    if (stop_replay) {
      break;
    }

    pending_text.erase(0, line_start);

    // Stop early if an unterminated line already exceeds the maximum bound (N-06).
    if (pending_text.size() > detail::max_journal_line_length) {
      break;
    }
  }

  const auto file_size = ::lseek(descriptor_, 0, SEEK_END);

  if (file_size < 0) {
    throw std::runtime_error{
        platform::format_posix_error("journal lseek", options_.path.string(), errno)};
  }

  const auto file_size_bytes = static_cast<std::size_t>(file_size);

  if (file_size_bytes > valid_offset) {
    discarded_on_open_ = file_size_bytes - valid_offset;
    detail::truncate_journal_tail(descriptor_, valid_offset, options_.path, options_.sync_on_write);
  }

  if (acks_replayed > 0) {
    compact();
  }
}

auto JournalReadingQueue::compact() -> void {
  const int reopened = detail::atomic_replace_journal(
      options_.path, options_.sync_on_write,
      [this](int temporary_descriptor, const std::filesystem::path& temporary_path) {
        // Persist per-equipment sequence watermarks first so sequence numbering never
        // resets to 1 even when compacting an empty queue (D-01).
        for (const auto& [equipment, sequence] : last_sequences_) {
          detail::write_all(temporary_descriptor, detail::format_sequence_line(equipment, sequence),
                            temporary_path);
        }

        for (const auto& reading : pending_) {
          detail::write_all(temporary_descriptor,
                            detail::format_push_line(serialization::to_journal_record(reading)),
                            temporary_path);
        }
      });

  ::close(descriptor_);
  descriptor_ = reopened;
  acks_since_compaction_ = 0;
}

} // namespace dauercollect::queue
