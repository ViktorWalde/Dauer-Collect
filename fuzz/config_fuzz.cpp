// Target: command-line parsing (`parse_config`).
//
// Input is split into arguments on NUL bytes, matching how the kernel passes `argv`.
// Properties:
//   1. never throws: invalid arguments are user errors and must return an error result;
//   2. every error includes a non-empty message; success never returns a partial config;
//   3. accepted configurations obey the invariants assumed by the rest of the program.

#include "dauercollect/app/config.hpp"
#include "support/fuzz_input.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;

// NOLINTNEXTLINE(readability-identifier-naming): required by the libFuzzer entry-point ABI.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  const auto text = FuzzInput::as_string(std::span{data, size});

  std::vector<std::string_view> arguments;
  std::size_t start = 0;

  while (start <= text.size()) {
    const auto end = text.find('\0', start);
    const auto stop = end == std::string::npos ? text.size() : end;
    arguments.push_back(std::string_view{text}.substr(start, stop - start));
    start = stop + 1;
  }

  try {
    const auto result = dauercollect::app::parse_config(arguments);

    if (result.help_requested) {
      require(!result.config.has_value(), "--help must not return a config");
      return 0;
    }

    if (!result.config.has_value()) {
      require(!result.message.empty(), "configuration error must explain what is wrong");
      return 0;
    }

    require(result.config->max_readings_per_cycle > 0,
            "zero max_readings_per_cycle would never drain the queue");
  } catch (const std::exception& error) {
    require(false, std::string{"parse_config must not throw: "} + error.what());
  }

  return 0;
}
