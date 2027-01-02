#pragma once

#include <filesystem>
#include <random>
#include <string>
#include <system_error>

namespace dauercollect::testing {

/// Scoped temporary directory for a single test case, removed on destruction.
///
/// Each instance picks a random name instead of a fixed path: test cases sharing a path
/// would pass in isolation and fail when run concurrently, which is the kind of bug people
/// misdiagnose as a "flaky test" instead of a broken test.
class TemporaryDirectory final {
public:
  TemporaryDirectory() {
    std::random_device entropy;
    auto candidate =
        std::filesystem::temp_directory_path() / ("dauercollect-test-" + std::to_string(entropy()));

    while (std::filesystem::exists(candidate)) {
      candidate = std::filesystem::temp_directory_path() /
                  ("dauercollect-test-" + std::to_string(entropy()));
    }

    std::filesystem::create_directories(candidate);
    path_ = candidate;
  }

  TemporaryDirectory(const TemporaryDirectory&) = delete;
  TemporaryDirectory(TemporaryDirectory&&) = delete;
  auto operator=(const TemporaryDirectory&) -> TemporaryDirectory& = delete;
  auto operator=(TemporaryDirectory&&) -> TemporaryDirectory& = delete;

  ~TemporaryDirectory() {
    // Destructors must not throw; the `error_code` overload is the only safe way to clean up
    // here. Failing cleanup leaves files in /tmp, which is preferable to aborting the test
    // binary and losing the test report.
    std::error_code error;
    std::filesystem::remove_all(path_, error);
  }

  [[nodiscard]] auto path() const -> const std::filesystem::path& { return path_; }

  [[nodiscard]] auto file(const std::string& name) const -> std::filesystem::path {
    return path_ / name;
  }

private:
  std::filesystem::path path_;
};

} // namespace dauercollect::testing
