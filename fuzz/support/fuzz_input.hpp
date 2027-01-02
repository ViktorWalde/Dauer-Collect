#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>

namespace dauercollect::fuzzing {

/// Property violation: reports the broken invariant, prints source location, and aborts.
///
/// `abort` rather than throwing: libFuzzer treats `SIGABRT` as a crash finding and saves the
/// triggering input, and the regression runner (`standalone_main.cpp`) turns the same signal
/// into a failed test. An exception could be swallowed by a `catch` block inside the code
/// under test, hiding the exact defect the fuzz target exists to surface.
[[noreturn]] inline auto violated(std::string_view property, std::source_location where) -> void {
  std::cerr << "property violated: " << property << '\n'
            << "  at: " << where.file_name() << ':' << where.line() << '\n';
  std::abort();
}

inline auto require(bool condition, std::string_view property,
                    std::source_location where = std::source_location::current()) -> void {
  if (!condition) {
    violated(property, where);
  }
}

/// Combined `require(optional.has_value())` and dereference in one step. With `[[noreturn]]`
/// on `violated`, clang-tidy's flow analysis proves the optional is engaged before access;
/// through a separate `require`, it cannot prove that and every call would need a NOLINT.
template <typename T>
[[nodiscard]] auto require_value(const std::optional<T>& value, std::string_view property,
                                 std::source_location where = std::source_location::current())
    -> const T& {
  if (!value.has_value()) {
    violated(property, where);
  }
  return *value;
}

/// A temporary optional would return a dangling reference; callers must bind it first.
template <typename T>
auto require_value(const std::optional<T>&& value, std::string_view property,
                   std::source_location where = std::source_location::current())
    -> const T& = delete;

/// Consumes raw fuzzer bytes as structured values.
///
/// Minimal equivalent of LLVM's `FuzzedDataProvider`, written here because that header ships
/// only with clang: our targets also compile under gcc so corpus regression runs in every
/// preset, including under Valgrind. Exhausted input is never an error: reads yield zero or
/// empty, keeping the target deterministic for any input size.
class FuzzInput final {
public:
  explicit FuzzInput(std::span<const std::uint8_t> bytes) noexcept : bytes_{bytes} {}

  [[nodiscard]] auto empty() const noexcept -> bool { return position_ >= bytes_.size(); }

  [[nodiscard]] auto remaining() const noexcept -> std::size_t {
    return empty() ? 0 : bytes_.size() - position_;
  }

  /// Little-endian integer assembled from up to `sizeof(Integer)` bytes of input.
  template <std::unsigned_integral Integer> [[nodiscard]] auto take_integral() noexcept -> Integer {
    Integer value{0};

    for (std::size_t index = 0; index < sizeof(Integer) && !empty(); ++index) {
      value =
          static_cast<Integer>(value | (static_cast<Integer>(bytes_[position_]) << (8U * index)));
      ++position_;
    }

    return value;
  }

  [[nodiscard]] auto take_bool() noexcept -> bool {
    return (take_integral<std::uint8_t>() & 1U) != 0U;
  }

  /// Up to `count` bytes, zero-copy.
  [[nodiscard]] auto take_bytes(std::size_t count) noexcept -> std::span<const std::uint8_t> {
    const auto taken = std::min(count, remaining());
    const auto view = bytes_.subspan(position_, taken);
    position_ += taken;
    return view;
  }

  /// Length-prefixed string (1-byte length), capped at `max_length`.
  [[nodiscard]] auto take_short_string(std::size_t max_length) -> std::string {
    const auto length = std::min<std::size_t>(take_integral<std::uint8_t>(), max_length);
    return as_string(take_bytes(length));
  }

  /// All remaining input bytes as text.
  [[nodiscard]] auto take_remaining_string() -> std::string {
    return as_string(take_bytes(remaining()));
  }

  [[nodiscard]] static auto as_string(std::span<const std::uint8_t> bytes) -> std::string {
    std::string text;
    text.reserve(bytes.size());

    for (const auto byte : bytes) {
      text.push_back(static_cast<char>(byte));
    }

    return text;
  }

private:
  std::span<const std::uint8_t> bytes_;
  std::size_t position_{0};
};

} // namespace dauercollect::fuzzing
