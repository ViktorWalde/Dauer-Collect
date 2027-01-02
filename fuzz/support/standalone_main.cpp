// Deterministic corpus runner used when a target is not linked against libFuzzer.
//
// Under gcc, Valgrind, or the `debug` preset, the exact same `LLVMFuzzerTestOneInput` runs
// once over every versioned corpus file in lexicographical order. This turns every historical
// fuzzer finding into a standard regression test that runs on any compiler without depending
// on time, seeds, or luck.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// NOLINTNEXTLINE(readability-identifier-naming): required by the libFuzzer entry-point ABI.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int;

namespace {

[[nodiscard]] auto read_file(const std::filesystem::path& path) -> std::string {
  // Sized read instead of `istreambuf_iterator`: under -O2/-O3, GCC 14 inlines the iterator
  // into libstdc++ and triggers `-Wnull-dereference` there (see tests/queue_tests.cpp).
  std::ifstream input{path, std::ios::binary | std::ios::ate};
  if (!input) {
    std::cerr << "unreadable corpus input: " << path << '\n';
    std::exit(EXIT_FAILURE);
  }
  std::string content(static_cast<std::size_t>(input.tellg()), '\0');
  input.seekg(0);
  input.read(content.data(), static_cast<std::streamsize>(content.size()));
  if (!input) {
    std::cerr << "unreadable corpus input: " << path << '\n';
    std::exit(EXIT_FAILURE);
  }
  return content;
}

/// Files to execute in deterministic order: directories expand to their regular files.
[[nodiscard]] auto collect_inputs(std::span<char*> arguments)
    -> std::vector<std::filesystem::path> {
  std::vector<std::filesystem::path> inputs;

  for (const char* argument : arguments) {
    const std::filesystem::path path{argument};

    // A missing path fails instead of silently running an empty input: a mistyped corpus
    // directory in CMake would otherwise pass by executing nothing.
    if (!std::filesystem::exists(path)) {
      std::cerr << "missing corpus input: " << path << '\n';
      std::exit(EXIT_FAILURE);
    }
    if (std::filesystem::is_directory(path)) {
      for (const auto& entry : std::filesystem::directory_iterator{path}) {
        if (entry.is_regular_file()) {
          inputs.push_back(entry.path());
        }
      }
    } else {
      inputs.push_back(path);
    }
  }

  // `directory_iterator` does not guarantee order. Without sorting, different hosts would
  // replay the corpus in different orders, making stateful bugs non-reproducible.
  std::ranges::sort(inputs);
  return inputs;
}

} // namespace

auto main(int argc, char** argv) -> int {
  const std::span arguments{argv, static_cast<std::size_t>(argc)};
  const auto inputs = collect_inputs(arguments.subspan(1));

  // Reject an empty corpus rather than passing: a wrong CMake path would otherwise turn the
  // entire regression suite into a no-op pass.
  if (inputs.empty()) {
    std::cerr << "no corpus inputs found\n";
    return EXIT_FAILURE;
  }

  for (const auto& input : inputs) {
    const auto bytes = read_file(input);
    // Exact-sized heap copy with zero slack: any 1-byte over-read trips ASan immediately
    // instead of reading valid adjacent memory.
    const std::vector<std::uint8_t> exact{bytes.begin(), bytes.end()};
    static_cast<void>(LLVMFuzzerTestOneInput(exact.data(), exact.size()));
  }

  std::cout << "ok: " << inputs.size() << " corpus inputs\n";
  return EXIT_SUCCESS;
}
