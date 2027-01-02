#pragma once

#include <cstddef>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace dauercollect::testing {

/// Minimal zero-dependency test harness used by CTest targets.
///
/// Three deliberate design choices:
/// - failures never abort execution: every test case runs so the final summary reports all
///   failures at once instead of one per compile-test cycle;
/// - the process terminates via normal `return` from `main`, never `std::exit`, so
///   destructors run and sanitizer presets inspect a clean shutdown;
/// - every failure captures file and line via `std::source_location`, so messages describe
///   the violated rule without repeating where it lives.
class TestRunner final {
public:
  /// Runs a named test case, passing this runner to `body`.
  ///
  /// Any escaping exception becomes a failure for this case rather than aborting the
  /// process: one broken test must not hide results from the remaining cases.
  template <typename Callable>
  auto run(std::string_view name, Callable&& body,
           std::source_location where = std::source_location::current()) -> void {
    current_case_ = name;
    ++cases_;

    try {
      std::forward<Callable>(body)(*this);
    } catch (const std::exception& error) {
      fail(std::string{"unexpected exception: "} + error.what(), where);
    } catch (...) {
      fail("unexpected exception of unknown type", where);
    }

    current_case_ = {};
  }

  /// Asserts a condition. `message` describes the invariant that should hold.
  auto expect(bool condition, std::string_view message,
              std::source_location where = std::source_location::current()) -> void {
    ++checks_;

    if (!condition) {
      fail(std::string{message}, where);
    }
  }

  /// Asserts that `body` throws `Exception`. Fails if nothing or a different type is thrown.
  ///
  /// Distinguishing the two cases matters: "did not validate" and "validated and threw the
  /// wrong type" have different root causes, and a hand-rolled try/catch conflates them.
  template <typename Exception, typename Callable>
  auto expect_throws(Callable&& body, std::string_view message,
                     std::source_location where = std::source_location::current()) -> void {
    ++checks_;

    try {
      std::forward<Callable>(body)();
    } catch (const Exception&) {
      return;
    } catch (...) {
      fail(std::string{message} + " (threw a different exception type)", where);
      return;
    }

    fail(std::string{message} + " (did not throw)", where);
  }

  /// Final summary and process exit code for `main`.
  [[nodiscard]] auto report() const -> int {
    if (failures_ == 0) {
      std::cout << "ok: " << cases_ << " cases, " << checks_ << " checks\n";
      return EXIT_SUCCESS;
    }

    std::cerr << "FAILED: " << failures_ << " check(s) of " << checks_ << " across " << cases_
              << " cases\n";
    return EXIT_FAILURE;
  }

private:
  auto fail(const std::string& message, const std::source_location& where) -> void {
    ++failures_;

    std::cerr << "case: " << current_case_ << '\n'
              << "  failure: " << message << '\n'
              << "  at:      " << where.file_name() << ':' << where.line() << '\n';
  }

  std::string_view current_case_;
  std::size_t cases_{0};
  std::size_t checks_{0};
  std::size_t failures_{0};
};

} // namespace dauercollect::testing
