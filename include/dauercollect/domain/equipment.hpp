#pragma once

#include <string>

namespace dauercollect::domain {

class Equipment final {
public:
  Equipment(std::string fleet, std::string id);

  [[nodiscard]] auto fleet() const noexcept -> const std::string&;
  [[nodiscard]] auto id() const noexcept -> const std::string&;
  [[nodiscard]] auto topic_name() const -> std::string;

private:
  std::string fleet_;
  std::string id_;
};

[[nodiscard]] auto operator==(const Equipment& lhs, const Equipment& rhs) noexcept -> bool;

} // namespace dauercollect::domain
