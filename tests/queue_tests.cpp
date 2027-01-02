#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"
#include "dauercollect/platform/crc32.hpp"
#include "dauercollect/queue/in_memory_reading_queue.hpp"
#include "dauercollect/queue/journal_reading_queue.hpp"
#include "dauercollect/queue/reading_queue.hpp"
#include "dauercollect/serialization/reading_json.hpp"
#include "support/reading_fixtures.hpp"
#include "support/temporary_directory.hpp"
#include "support/test_harness.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using dauercollect::testing::sample_reading;
using dauercollect::testing::TemporaryDirectory;
using dauercollect::testing::TestRunner;

namespace {

using dauercollect::queue::JournalReadingQueue;

[[nodiscard]] auto journal_options(const TemporaryDirectory& directory,
                                   std::size_t compaction_threshold = 1024)
    -> JournalReadingQueue::Options {
  // Disable `sync_on_write` in logic tests: these cases verify format and recovery, and an
  // `fsync` per record would slow the suite down without proving anything extra. The crash
  // safety test that requires durability runs in its own test binary.
  return JournalReadingQueue::Options{.path = directory.file("queue.journal"),
                                      .compaction_threshold = compaction_threshold,
                                      .sync_on_write = false};
}

/// Shared contract for both queues, executed against any implementation of the port.
///
/// Written once and run twice: prevents the in-memory and durable queues from silently
/// diverging, which would break their substitutability in higher-layer tests.
auto check_queue_contract(TestRunner& runner, dauercollect::queue::ReadingQueue& queue,
                          const std::string& label) -> void {
  runner.expect(queue.depth() == 0, label + ": new queue must be empty");
  runner.expect(!queue.peek().has_value(), label + ": empty queue must not yield a reading");

  queue.push(sample_reading(1));
  queue.push(sample_reading(2));

  runner.expect(queue.depth() == 2, label + ": push must increase depth");
  runner.expect(queue.peek() == sample_reading(1), label + ": peek must return the oldest reading");
  runner.expect(queue.depth() == 2, label + ": peek must not remove from the queue");

  queue.ack(sample_reading(1));
  runner.expect(queue.depth() == 1, label + ": ack must remove the acknowledged reading");
  runner.expect(queue.peek() == sample_reading(2), label + ": next pending reading must advance");

  // Acknowledging something that is not at the front signals a caller bug. The queue keeps
  // the pending reading instead of discarding the wrong one: duplicates are recoverable,
  // data loss is not.
  queue.ack(sample_reading(99));
  runner.expect(queue.depth() == 1, label + ": out-of-order ack must not drop a reading");

  queue.ack(sample_reading(2));
  runner.expect(queue.depth() == 0, label + ": queue must empty after acknowledging everything");
}

auto in_memory_queue_follows_the_contract(TestRunner& runner) -> void {
  dauercollect::queue::InMemoryReadingQueue queue;
  check_queue_contract(runner, queue, "in-memory");
}

auto journal_queue_follows_the_contract(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  JournalReadingQueue queue{journal_options(directory)};
  check_queue_contract(runner, queue, "journal");
}

auto journal_survives_reopening(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory);

  {
    JournalReadingQueue queue{options};
    queue.push(sample_reading(1));
    queue.push(sample_reading(2));
    queue.push(sample_reading(3));
    queue.ack(sample_reading(1));
  }

  const JournalReadingQueue reopened{options};

  runner.expect(reopened.depth() == 2, "reopening must recover exactly the pending readings");
  runner.expect(reopened.peek() == sample_reading(2), "pending order must be preserved");
  runner.expect(reopened.recovered().size() == 2,
                "recovered() must expose pending readings to inspect recovered backlog");
  runner.expect(reopened.discarded_on_open() == 0, "clean close must leave no trailing garbage");
}

auto journal_discards_a_torn_write_and_keeps_the_rest(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory);

  {
    JournalReadingQueue queue{options};
    queue.push(sample_reading(1));
    queue.push(sample_reading(2));
  }

  // Simulate power loss halfway through writing the third record: half a line reached disk,
  // with no trailing newline.
  {
    std::ofstream torn{options.path, std::ios::binary | std::ios::app};
    torn << R"(P 1234abcd {"fleet":"fazenda-nor)";
  }

  {
    JournalReadingQueue reopened{options};

    runner.expect(reopened.depth() == 2,
                  "interrupted write must not take previously committed readings down with it");
    runner.expect(reopened.discarded_on_open() > 0, "truncated tail bytes must be counted");

    // Recovery must be idempotent: the file was truncated, so a second open must find zero
    // discarded bytes and continue accepting new writes cleanly.
    reopened.push(sample_reading(3));
  }

  const JournalReadingQueue again{options};
  runner.expect(again.depth() == 3, "writes after recovery must survive the next restart");
  runner.expect(again.discarded_on_open() == 0, "tail truncation must be permanent");
}

auto journal_rejects_a_record_with_a_flipped_byte(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory);

  {
    JournalReadingQueue queue{options};
    queue.push(sample_reading(1));
    queue.push(sample_reading(2));
  }

  // Flip one byte in the second line's payload while keeping length and newline intact. Only
  // the CRC catches this: the JSON remains valid, while `raw_value` silently changed.
  std::string content;
  {
    // Sized read instead of `istreambuf_iterator`: under -O3, GCC 14 inlines the iterator
    // path into libstdc++ and triggers `-Wnull-dereference` inside standard library code.
    // With `-Werror`, that breaks the entire release preset. `seekg`/`read` avoids that path.
    std::ifstream input{options.path, std::ios::binary | std::ios::ate};
    content.resize(static_cast<std::size_t>(input.tellg()));
    input.seekg(0);
    input.read(content.data(), static_cast<std::streamsize>(content.size()));
  }

  const auto second_line = content.find('\n') + 1;
  const auto target = content.find("\"raw_value\":", second_line) + 12;
  content[target] = content[target] == '9' ? '1' : '9';

  {
    std::ofstream output{options.path, std::ios::binary | std::ios::trunc};
    output << content;
  }

  const JournalReadingQueue reopened{options};

  runner.expect(reopened.depth() == 1, "record with flipped byte must be discarded");
  runner.expect(reopened.peek() == sample_reading(1), "preceding intact record must remain valid");
  runner.expect(reopened.discarded_on_open() > 0, "corruption must be counted");
}

auto journal_compacts_without_losing_pending_readings(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory, 4);

  {
    JournalReadingQueue queue{options};

    for (dauercollect::domain::Reading::Sequence sequence = 1; sequence <= 10; ++sequence) {
      queue.push(sample_reading(sequence));
    }

    const auto size_before = std::filesystem::file_size(options.path);

    for (dauercollect::domain::Reading::Sequence sequence = 1; sequence <= 8; ++sequence) {
      queue.ack(sample_reading(sequence));
    }

    const auto size_after = std::filesystem::file_size(options.path);

    runner.expect(size_after < size_before,
                  "compaction must shrink the file, not merely pause its growth");
    runner.expect(queue.depth() == 2, "compaction must not alter pending readings");

    // Compaction replaced the descriptor; subsequent writes must land in the newly active
    // file read on the next reopen.
    queue.push(sample_reading(11));
  }

  const JournalReadingQueue reopened{options};
  runner.expect(reopened.depth() == 3, "writes after compaction must survive restart");
  runner.expect(reopened.peek() == sample_reading(9),
                "oldest pending reading after compaction must be preserved");
}

auto journal_refuses_an_unusable_path(TestRunner& runner) -> void {
  runner.expect_throws<std::runtime_error>(
      [] {
        return JournalReadingQueue{
            JournalReadingQueue::Options{.path = "/path/that/does/not/exist/queue.journal",
                                         .compaction_threshold = 1024,
                                         .sync_on_write = false}};
      },
      "inaccessible journal path must fail on open instead of falling back to RAM");
}

// D-01: after draining and compacting the entire queue, reopening saw an empty `recovered()`
// list and sequence numbering restarted at 1, violating invariant 5.
auto journal_preserves_sequence_watermark_after_draining_and_compacting(TestRunner& runner)
    -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory, 4);
  const auto equipment = dauercollect::testing::sample_equipment();

  {
    JournalReadingQueue queue{options};

    for (dauercollect::domain::Reading::Sequence seq = 1; seq <= 6; ++seq) {
      queue.push(sample_reading(seq));
      queue.ack(sample_reading(seq));
    }

    runner.expect(queue.depth() == 0, "queue must be empty after acknowledging all readings");
  }

  // First restart (compacts the remaining 2 acks and persists the S watermark).
  {
    const JournalReadingQueue reopened{options};
    runner.expect(reopened.depth() == 0, "queue remains empty after restart");

    dauercollect::domain::SequenceGenerator sequences;

    for (const auto& [eq, seq] : reopened.last_sequences()) {
      sequences.observe(eq, seq);
    }

    runner.expect(sequences.next(equipment) == 7U,
                  "sequence must resume at 7 even after draining the queue (D-01)");
  }

  // Second restart with no intervening writes: the S watermark persists.
  {
    const JournalReadingQueue again{options};
    const auto found = again.last_sequences().find(equipment);
    runner.expect(found != again.last_sequences().end() && found->second == 6U,
                  "watermark must survive multiple consecutive restarts with an empty queue");
  }
}

// D-09 / RF-12 / F-26: two instances on the same journal would interleave lines and corrupt acks.
auto journal_rejects_concurrent_open_even_after_compaction(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory, 2);

  JournalReadingQueue owner{options};

  runner.expect_throws<std::runtime_error>(
      [&] { return JournalReadingQueue{options}; },
      "second instance on the same journal must fail while the first is open (D-09)");

  // Trigger compaction (`rename` swaps the journal inode); the `.lock` file lock must remain
  // effective against a second opener.
  owner.push(sample_reading(1));
  owner.push(sample_reading(2));
  owner.ack(sample_reading(1));
  owner.ack(sample_reading(2));

  runner.expect_throws<std::runtime_error>(
      [&] { return JournalReadingQueue{options}; },
      "exclusive lock must stay held even after compact()/rename (D-09)");
}

// N-06: a corrupted file lacking newlines must not grow RAM unboundedly during replay.
auto journal_caps_line_length_during_replay(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory);

  {
    JournalReadingQueue queue{options};
    queue.push(sample_reading(1));
  }

  // Append 32 KiB of continuous garbage without '\n' (well above the 8 KiB cap).
  {
    std::ofstream garbage{options.path, std::ios::binary | std::ios::app};
    const std::string giant_line(std::size_t{32} * 1024, 'X');
    garbage.write(giant_line.data(), static_cast<std::streamsize>(giant_line.size()));
  }

  {
    const JournalReadingQueue reopened{options};
    runner.expect(reopened.depth() == 1 && reopened.peek() == sample_reading(1),
                  "oversized line without '\\n' must halt replay while keeping valid readings");
    runner.expect(reopened.discarded_on_open() == std::size_t{32} * 1024,
                  "entire oversized line must be truncated and counted (N-06)");
  }

  {
    const JournalReadingQueue clean{options};
    runner.expect(clean.depth() == 1 && clean.discarded_on_open() == 0,
                  "reopening after truncating oversized line must be clean and idempotent");
  }

  // Also test an oversized line terminated by '\n'.
  {
    std::ofstream terminated{options.path, std::ios::binary | std::ios::app};
    const std::string overlong(std::size_t{9} * 1024, 'Y');
    terminated << overlong << '\n';
  }

  const JournalReadingQueue after_terminated{options};
  runner.expect(after_terminated.depth() == 1 && after_terminated.discarded_on_open() > 0,
                "oversized line even with '\\n' must be rejected and truncated (N-06)");
}

// N-07: `ftruncate` in replay and `compact` respect `sync_on_write` and reject invalid S lines.
auto journal_handles_sync_truncation_and_corrupt_watermark(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  auto options = journal_options(directory, 2);
  options.sync_on_write = true;

  {
    JournalReadingQueue queue{options};
    queue.push(sample_reading(1));
    queue.push(sample_reading(2));
    queue.ack(sample_reading(1));
    queue.ack(sample_reading(2));
  }

  const auto make_s_line = [](std::string_view payload) {
    return std::format("S {:08x} {}\n", dauercollect::platform::crc32(payload), payload);
  };

  // Exercise various invalid S line formats (bad CRC, short, malformed payloads with valid
  // CRC) and an orphan trailing `A`.
  const std::vector<std::string> corrupt_tails{
      "S 00000000 fazenda-norte colheitadeira-01 999\n",
      "S 123\n",
      "S zzzzzzzz f e 1\n",
      make_s_line("nospace"),
      make_s_line("one space"),
      make_s_line("a b c d"),
      make_s_line("f e 0"),
      make_s_line("a/b c 5"),
      "A\n",
  };

  for (const auto& bad_line : corrupt_tails) {
    {
      std::ofstream tail{options.path, std::ios::binary | std::ios::app};
      tail << bad_line;
    }

    const JournalReadingQueue reopened{options};
    const auto found = reopened.last_sequences().find(dauercollect::testing::sample_equipment());
    runner.expect(found != reopened.last_sequences().end() && found->second == 2U,
                  "prior valid watermark must prevail over corrupted line");
    runner.expect(reopened.discarded_on_open() == bad_line.size(),
                  "invalid trailing line must be truncated with fsync on replay (N-07)");
  }

  // Opening a directory as a journal file fails in `::open` after locking and cleans up fds.
  runner.expect_throws<std::runtime_error>(
      [&] {
        return JournalReadingQueue{JournalReadingQueue::Options{
            .path = directory.path(), .compaction_threshold = 4, .sync_on_write = false}};
      },
      "opening a directory as a journal must fail and release the lock");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("in-memory queue satisfies contract", in_memory_queue_follows_the_contract);
  runner.run("durable journal queue satisfies same contract", journal_queue_follows_the_contract);
  runner.run("journal recovers pending readings on reopen", journal_survives_reopening);
  runner.run("journal discards torn write and preserves committed prefix",
             journal_discards_a_torn_write_and_keeps_the_rest);
  runner.run("journal rejects flipped byte via CRC", journal_rejects_a_record_with_a_flipped_byte);
  runner.run("journal compacts without losing pending readings",
             journal_compacts_without_losing_pending_readings);
  runner.run("journal fails on unusable path", journal_refuses_an_unusable_path);
  runner.run("journal preserves sequence watermark when queue is empty (D-01)",
             journal_preserves_sequence_watermark_after_draining_and_compacting);
  runner.run("journal rejects concurrent open even after compaction (D-09 / RF-12)",
             journal_rejects_concurrent_open_even_after_compaction);
  runner.run("journal caps line length during replay (N-06)",
             journal_caps_line_length_during_replay);
  runner.run("journal syncs tail truncation and rejects corrupt S lines (N-07)",
             journal_handles_sync_truncation_and_corrupt_watermark);

  return runner.report();
}
