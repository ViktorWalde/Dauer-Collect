#include "dauercollect/domain/reading.hpp"
#include "dauercollect/queue/journal_reading_queue.hpp"
#include "support/reading_fixtures.hpp"
#include "support/temporary_directory.hpp"
#include "support/test_harness.hpp"

#include <algorithm>
#include <array>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

using dauercollect::domain::Reading;
using dauercollect::queue::JournalReadingQueue;
using dauercollect::testing::sample_reading;
using dauercollect::testing::TemporaryDirectory;
using dauercollect::testing::TestRunner;

namespace {

/// Number of push confirmations the parent waits for before killing the child.
///
/// Varying across rounds moves the kill point to different positions in the file. A single
/// fixed point would only exercise one write offset and could pass by coincidence.
constexpr std::array<std::size_t, 4> kill_after{3, 17, 41, 96};

/// Appends to the journal until killed, notifying the parent after each confirmed `push`.
///
/// Ordering matters: notification happens *after* `push` returns. That gives the test its
/// invariant -- every sequence read by the parent was accepted by the queue and therefore
/// must survive regardless of how the writer terminates afterward.
[[noreturn]] auto run_writer(const std::filesystem::path& journal, int notify_descriptor) -> void {
  JournalReadingQueue queue{JournalReadingQueue::Options{
      .path = journal, .compaction_threshold = 1024, .sync_on_write = true}};

  for (Reading::Sequence sequence = 1;; ++sequence) {
    queue.push(sample_reading(sequence));

    const auto confirmed = static_cast<std::uint64_t>(sequence);
    const auto written = ::write(notify_descriptor, &confirmed, sizeof(confirmed));

    if (std::cmp_not_equal(written, sizeof(confirmed))) {
      std::_Exit(EXIT_FAILURE);
    }
  }
}

/// Reads up to `count` confirmations from the child and returns the last confirmed sequence.
[[nodiscard]] auto await_confirmations(int notify_descriptor, std::size_t count) -> std::uint64_t {
  std::uint64_t last = 0;

  for (std::size_t index = 0; index < count; ++index) {
    std::array<char, sizeof(std::uint64_t)> buffer{};
    std::size_t received = 0;

    while (received < buffer.size()) {
      const auto remaining = std::span{buffer}.subspan(received);
      const auto result = ::read(notify_descriptor, remaining.data(), remaining.size());

      // Zero means the child exited before sending all requested confirmations. Returning
      // what was confirmed keeps verification honest: the test checks exactly the readings
      // accepted by the queue, not one more.
      if (result <= 0) {
        return last;
      }

      received += static_cast<std::size_t>(result);
    }

    std::uint64_t confirmed = 0;
    std::memcpy(&confirmed, buffer.data(), buffer.size());
    last = confirmed;
  }

  return last;
}

/// One round: write, kill with SIGKILL mid-flight, reopen, and verify durability.
auto run_one_round(TestRunner& runner, std::size_t confirmations) -> void {
  const TemporaryDirectory directory;
  const auto journal = directory.file("crash.journal");

  std::array<int, 2> channel{};

  if (::pipe(channel.data()) != 0) {
    runner.expect(false, "failed to create confirmation pipe");
    return;
  }

  const ::pid_t child = ::fork();

  if (child < 0) {
    ::close(channel[0]);
    ::close(channel[1]);
    runner.expect(false, "failed to fork writer process");
    return;
  }

  if (child == 0) {
    ::close(channel[0]);

    try {
      run_writer(journal, channel[1]);
    } catch (...) {
      // `_Exit` rather than `exit`: running inherited global destructors and flushing
      // forked stdio buffers in the child would produce duplicated side effects.
      std::_Exit(EXIT_FAILURE);
    }
  }

  ::close(channel[1]);

  const auto last_confirmed = await_confirmations(channel[0], confirmations);

  // SIGKILL rather than SIGTERM: the process gets no chance to close files, flush buffers,
  // or run destructors. This is the closest approximation to power loss without cutting
  // machine power -- noting that the OS page cache survives process death, so this test
  // proves crash durability while `fsync` extends that guarantee to power loss.
  ::kill(child, SIGKILL);

  int status = 0;
  ::waitpid(child, &status, 0);
  ::close(channel[0]);

  runner.expect(WIFSIGNALED(status) != 0 && WTERMSIG(status) == SIGKILL,
                "writer process must have been terminated by SIGKILL, not exited normally");
  runner.expect(last_confirmed >= confirmations,
                std::format("child must have confirmed at least {} readings", confirmations));

  std::size_t recovered_count = 0;

  {
    JournalReadingQueue reopened{JournalReadingQueue::Options{
        .path = journal, .compaction_threshold = 1024, .sync_on_write = true}};
    const auto recovered = reopened.recovered();
    recovered_count = recovered.size();

    // The guarantee is not "the file is identical", it is "nothing confirmed was lost". One
    // extra reading (an in-flight write that completed) is acceptable; one fewer is the
    // failure mode this project exists to prevent.
    runner.expect(recovered.size() >= last_confirmed,
                  std::format("after SIGKILL, {} confirmed readings had to survive, got {}",
                              last_confirmed, recovered.size()));

    bool every_confirmation_survived = true;

    for (std::uint64_t sequence = 1; sequence <= last_confirmed; ++sequence) {
      if (sequence > recovered.size() || !(recovered[sequence - 1] == sample_reading(sequence))) {
        every_confirmation_survived = false;
        break;
      }
    }

    runner.expect(
        every_confirmation_survived,
        "every confirmed reading must recover from disk in order with identical contents");

    // The truncated file must remain usable: the restarted process continues appending, and
    // those writes must survive the subsequent restart.
    reopened.push(sample_reading(last_confirmed + 1000));
  }

  const JournalReadingQueue again{JournalReadingQueue::Options{
      .path = journal, .compaction_threshold = 1024, .sync_on_write = true}};
  runner.expect(again.depth() == recovered_count + 1,
                "write after crash recovery must survive the next restart");
}

// D-09 / F-26: cross-process exclusive lock holds while the owner lives and is released by
// the kernel when the owner exits.
auto second_process_is_blocked_from_opening_same_journal(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto journal = directory.file("locked.journal");

  {
    const JournalReadingQueue owner{JournalReadingQueue::Options{
        .path = journal, .compaction_threshold = 1024, .sync_on_write = false}};

    const ::pid_t child = ::fork();

    if (child < 0) {
      runner.expect(false, "failed to fork child process to test journal lock (D-09)");
      return;
    }

    if (child == 0) {
      try {
        const JournalReadingQueue rival{JournalReadingQueue::Options{
            .path = journal, .compaction_threshold = 1024, .sync_on_write = false}};
        std::_Exit(EXIT_SUCCESS);
      } catch (const std::exception&) {
        std::_Exit(EXIT_FAILURE);
      }
    }

    int status = 0;
    ::waitpid(child, &status, 0);

    runner.expect(
        WIFEXITED(status) != 0 && WEXITSTATUS(status) == EXIT_FAILURE,
        "second process must not open the same journal while the first is running (D-09)");
  }

  // Once the owner closes the journal, another opener succeeds normally.
  const JournalReadingQueue next_owner{JournalReadingQueue::Options{
      .path = journal, .compaction_threshold = 1024, .sync_on_write = false}};
  runner.expect(next_owner.depth() == 0, "journal must open again after the owner closes");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  for (const auto confirmations : kill_after) {
    runner.run("durable queue survives mid-flight SIGKILL",
               [confirmations](TestRunner& inner) { run_one_round(inner, confirmations); });
  }

  runner.run("second process is blocked from opening same journal (D-09 / F-26)",
             second_process_is_blocked_from_opening_same_journal);

  return runner.report();
}
