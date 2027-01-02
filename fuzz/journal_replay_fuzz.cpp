// Target: durable queue recovery from arbitrary file contents.
//
// This is the project's most critical fuzz target. The journal is whatever remains on disk
// after power loss, half-written sectors, worn SD cards, or manual edits; opening it must
// handle arbitrary contents without crashing the collector or losing intact records.
// Properties:
//   1. opening never throws because of file contents (only OS errors justify throwing);
//   2. truncation is strictly tail-only: after open, the file is either a prefix of the
//      original or the compacted form of recovered watermarks and readings -- never novel data;
//   3. recovery is idempotent: reopening discards zero bytes and returns identical state;
//   4. subsequent appends land in the active file: push + reopen returns prior + new, and
//      ack + reopen removes exactly the front element while preserving watermarks.

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"
#include "dauercollect/platform/crc32.hpp"
#include "dauercollect/queue/journal_reading_queue.hpp"
#include "dauercollect/serialization/reading_json.hpp"
#include "support/fuzz_input.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

using dauercollect::domain::Reading;
using dauercollect::fuzzing::require;
using dauercollect::queue::JournalReadingQueue;

namespace {

/// Per-process scratch directory, created once.
///
/// Prefers `/dev/shm`: the target opens and rewrites a file every execution, and real disk
/// I/O would throttle fuzzing to a few hundred executions per second. The PID suffix keeps
/// parallel libFuzzer workers (`-fork`/`-jobs`) isolated.
[[nodiscard]] auto work_directory() -> const std::filesystem::path& {
  static const std::filesystem::path directory = [] {
    const std::filesystem::path shm{"/dev/shm"};
    const auto base =
        std::filesystem::is_directory(shm) ? shm : std::filesystem::temp_directory_path();
    auto path = base / ("dauercollect-fuzz-" + std::to_string(::getpid()));
    std::filesystem::create_directories(path);
    return path;
  }();
  return directory;
}

auto write_file(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) -> void {
  std::ofstream output{path, std::ios::binary | std::ios::trunc};
  // Copy into `char` instead of reinterpret_cast: this is test code where copy cost is tiny.
  const std::string text(bytes.begin(), bytes.end());
  output.write(text.data(), static_cast<std::streamsize>(text.size()));
}

[[nodiscard]] auto read_file(const std::filesystem::path& path) -> std::string {
  // Sized read instead of `istreambuf_iterator`: under -O2/-O3, GCC 14 inlines the iterator
  // into libstdc++ and triggers `-Wnull-dereference` there (see tests/queue_tests.cpp).
  std::ifstream input{path, std::ios::binary | std::ios::ate};
  std::string content(static_cast<std::size_t>(input.tellg()), '\0');
  input.seekg(0);
  input.read(content.data(), static_cast<std::streamsize>(content.size()));
  return content;
}

[[nodiscard]] auto options_for(const std::filesystem::path& path) -> JournalReadingQueue::Options {
  // Disable `sync_on_write`: this target verifies logical recovery, and an fsync per run
  // would slow fuzzing by two orders of magnitude without proving anything extra. Disk sync
  // durability is verified by `crash_safety_tests`.
  return JournalReadingQueue::Options{
      .path = path, .compaction_threshold = 1U << 20U, .sync_on_write = false};
}

/// Expected compacted format: `S <crc> ...` watermarks followed by `P <crc> ...` readings.
///
/// Reconstructed independently from public APIs rather than copied from the queue so any
/// drift from the documented wire format fails property 2.
[[nodiscard]] auto
compacted_form(const std::map<dauercollect::domain::Equipment, Reading::Sequence>& watermarks,
               const std::vector<Reading>& readings) -> std::string {
  std::string text;

  for (const auto& [equipment, sequence] : watermarks) {
    const auto payload = std::format("{} {} {}", equipment.fleet(), equipment.id(), sequence);
    text += std::format("S {:08x} {}\n", dauercollect::platform::crc32(payload), payload);
  }

  for (const auto& reading : readings) {
    const auto record = dauercollect::serialization::to_journal_record(reading);
    text += std::format("P {:08x} {}\n", dauercollect::platform::crc32(record), record);
  }

  return text;
}

[[nodiscard]] auto fresh_reading(const std::vector<Reading>& existing) -> Reading {
  const auto last = existing.empty() ? Reading::Sequence{0} : existing.back().sequence();
  const auto sequence =
      last == std::numeric_limits<Reading::Sequence>::max() ? Reading::Sequence{1} : last + 1;
  return Reading{
      dauercollect::domain::Equipment{"fuzz", "replay"}, dauercollect::domain::Spn{190U}, 4242U,
      dauercollect::domain::Timestamp{std::chrono::milliseconds{1'700'000'000'000}}, sequence};
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): required by the libFuzzer entry-point ABI.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  const std::span bytes{data, size};
  const auto path = work_directory() / "queue.journal";
  const auto original = dauercollect::fuzzing::FuzzInput::as_string(bytes);

  std::filesystem::remove(path.string() + ".compact");
  write_file(path, bytes);

  std::vector<Reading> recovered;
  std::map<dauercollect::domain::Equipment, Reading::Sequence> watermarks;
  std::size_t discarded = 0;

  try {
    const JournalReadingQueue queue{options_for(path)};
    recovered = queue.recovered();
    watermarks = queue.last_sequences();
    discarded = queue.discarded_on_open();
  } catch (const std::exception& error) {
    require(false, std::string{"opening a corrupted journal must not throw: "} + error.what());
  }

  const auto after_open = read_file(path);
  require(discarded <= original.size(), "cannot discard more bytes than the file contained");

  const bool is_prefix =
      after_open.size() + discarded == original.size() && original.starts_with(after_open);
  require(is_prefix || after_open == compacted_form(watermarks, recovered),
          "open may only truncate the tail or compact recovered readings");

  // Property 3: idempotence (pending readings and watermarks).
  {
    const JournalReadingQueue again{options_for(path)};
    require(again.discarded_on_open() == 0, "second open must discard zero bytes");
    require(again.recovered() == recovered, "second open must recover the exact same readings");
    require(again.last_sequences() == watermarks,
            "second open must preserve the exact same watermarks");
  }

  // Property 4a: push after recovery.
  const auto extra = fresh_reading(recovered);
  {
    JournalReadingQueue queue{options_for(path)};
    queue.push(extra);
  }

  auto expected = recovered;
  expected.push_back(extra);

  {
    JournalReadingQueue queue{options_for(path)};
    require(queue.discarded_on_open() == 0, "push after recovery must not leave an invalid tail");
    require(queue.recovered() == expected, "push after recovery must append after prior readings");

    // Property 4b: ack the front reading.
    queue.ack(expected.front());
  }

  expected.erase(expected.begin());

  {
    const JournalReadingQueue queue{options_for(path)};
    require(queue.discarded_on_open() == 0, "ack after recovery must not leave an invalid tail");
    require(queue.recovered() == expected, "ack after recovery must remove exactly the front item");
    // Property 5 (D-01): watermark never moves backward after ack + compaction.
    const auto found = queue.last_sequences().find(extra.equipment());
    require(found != queue.last_sequences().end() && found->second >= extra.sequence(),
            "watermark must survive ack and compaction");
  }

  std::error_code ignored;
  std::filesystem::remove(path, ignored);
  std::filesystem::remove(path.string() + ".lock", ignored);
  return 0;
}
