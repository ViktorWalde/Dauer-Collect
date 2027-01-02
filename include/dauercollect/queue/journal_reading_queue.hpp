#pragma once

/// Responsibility: Orchestrate the durable append-only reading queue by coordinating
/// wire-format encoding/decoding (`journal_format`) and POSIX durability primitives
/// (`journal_file`).
/// Role: orchestrator
/// Orchestrated by: app/collector, apps/dauercollect
/// Criticality: data, availability [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Durable Queue

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/queue/reading_queue.hpp"

#include <cstddef>
#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <string_view>
#include <vector>

namespace dauercollect::queue {

/// Durable append-only file queue, serving as the source of truth for unacknowledged
/// readings.
///
/// Design rationale:
///
/// - **Append-only.** Always writing at the end turns queue updates into a single sequential
///   write. In-place structures would need multi-sector atomic writes to stay consistent
///   across power loss; an append can only finish completely or be truncated, and truncation
///   is detectable.
/// - **Per-record CRC.** A complete write is not the same as an intact write: SD cards and
///   eMMC flash can return partially written sectors after power loss. The CRC separates a
///   valid line from one that came back altered.
/// - **Separate `ack` marker.** Removing a published reading in place would require
///   rewriting the file on every acknowledgement. A single-line marker records that the head
///   was delivered, deferring rewrite cost until compaction.
/// - **Atomic compaction.** The file grows as `ack` markers accumulate; past a threshold, it
///   is rewritten with only pending readings and sequence watermarks to a temporary file
///   followed by `rename`. Either the new file appears whole, or the old one remains valid.
///
/// Accepted consequence: confirmed `push` and persisted `ack` are distinct points, so a
/// crash between publish and ack replays the reading. That is the at-least-once delivery
/// contract -- duplicates are deduplicated by sequence on the consumer, whereas data loss
/// has no recovery.
class JournalReadingQueue final : public ReadingQueue {
public:
  struct Options final {
    /// Journal file path. The file is created if missing, but the parent directory must
    /// exist **and be readable by the process**: with `sync_on_write`, opening syncs the
    /// directory so the filename itself survives power loss, which requires opening the
    /// directory. A write-only directory (mode `0300`) would allow creating the file without
    /// guaranteeing directory durability, so opening fails rather than silently degrading.
    std::filesystem::path path;

    /// Number of accumulated `ack` markers that triggers compaction.
    ///
    /// Too low wastes writes constantly; too high lets the file grow unnecessarily. The
    /// default spans a few seconds of telemetry, not hours.
    std::size_t compaction_threshold{1024};

    /// Call `fsync` after every record.
    ///
    /// Enabled by default, making "reading accepted" mean "survives power loss" rather than
    /// merely "reached the OS page cache". Disabling trades durability for throughput and
    /// only makes sense on a test bench.
    bool sync_on_write{true};
  };

  /// Opens (or creates) the journal and reconstructs the pending queue from disk.
  ///
  /// Throws `std::runtime_error` if the file cannot be opened or read: there is no usable
  /// queue without it, and falling back to RAM while hiding the error would violate the
  /// durability promise precisely when it matters.
  explicit JournalReadingQueue(Options options);

  JournalReadingQueue(const JournalReadingQueue&) = delete;
  JournalReadingQueue(JournalReadingQueue&&) = delete;
  auto operator=(const JournalReadingQueue&) -> JournalReadingQueue& = delete;
  auto operator=(JournalReadingQueue&&) -> JournalReadingQueue& = delete;
  ~JournalReadingQueue() override;

  auto push(domain::Reading reading) -> void override;
  [[nodiscard]] auto peek() const -> std::optional<domain::Reading> override;
  auto ack(const domain::Reading& reading) -> void override;
  [[nodiscard]] auto depth() const noexcept -> std::size_t override;

  /// Readings recovered from disk on open, in the order they will be republished.
  ///
  /// Used to inspect recovered pending backlog. To re-seed the sequence generator even when
  /// the queue was completely drained (D-01), use `last_sequences()`.
  [[nodiscard]] auto recovered() const -> std::vector<domain::Reading>;

  /// Highest sequence observed per equipment, preserved even after compacting an empty
  /// queue.
  ///
  /// Resolves D-01: keeping watermarks independent of pending readings prevents sequences
  /// from resetting to 1 after restarting with an empty queue.
  [[nodiscard]] auto last_sequences() const
      -> const std::map<domain::Equipment, domain::Reading::Sequence>&;

  /// Bytes discarded on open due to invalid CRC, malformed format, or truncation.
  ///
  /// Measured in **bytes** rather than records because recovery truncates the file tail from
  /// the first invalid line onward: an interrupted write leaves a partial line that is not a
  /// complete record, and counting "records" would invent a count for a fragment that never
  /// was one.
  ///
  /// Any non-zero value means a crash occurred mid-write or real corruption happened, which
  /// must be surfaced in logs instead of silently absorbed.
  [[nodiscard]] auto discarded_on_open() const noexcept -> std::size_t;

private:
  /// `const` because it does not mutate in-memory object state; only the file behind the
  /// descriptor changes. Marking it non-const would imply the in-memory queue changed too.
  auto append_line(char marker, std::string_view payload) const -> void;
  auto record_sequence(const domain::Equipment& equipment, domain::Reading::Sequence sequence)
      -> void;
  auto replay() -> void;
  auto compact() -> void;

  Options options_;
  int lock_descriptor_{-1};
  int descriptor_{-1};
  std::deque<domain::Reading> pending_;
  std::map<domain::Equipment, domain::Reading::Sequence> last_sequences_;
  std::size_t acks_since_compaction_{0};
  std::size_t discarded_on_open_{0};
};

} // namespace dauercollect::queue
