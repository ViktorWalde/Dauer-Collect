#include "dauercollect/domain/equipment.hpp"

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace dauercollect::domain {
namespace {

[[nodiscard]] auto is_blank(std::string_view value) noexcept -> bool {
  return value.find_first_not_of(" \t\n\r") == std::string_view::npos;
}

[[nodiscard]] auto contains_topic_separator(std::string_view value) noexcept -> bool {
  return value.contains('/');
}

} // namespace

Equipment::Equipment(std::string fleet, std::string id)
    : fleet_{std::move(fleet)}, id_{std::move(id)} {
  if (is_blank(fleet_)) {
    throw std::invalid_argument{"equipment fleet must not be blank"};
  }

  if (is_blank(id_)) {
    throw std::invalid_argument{"equipment id must not be blank"};
  }

  if (contains_topic_separator(fleet_) || contains_topic_separator(id_)) {
    throw std::invalid_argument{"equipment identity must not contain topic separator"};
  }
}

auto Equipment::fleet() const noexcept -> const std::string& {
  return fleet_;
}

auto Equipment::id() const noexcept -> const std::string& {
  return id_;
}

auto Equipment::topic_name() const -> std::string {
  return fleet_ + "/" + id_;
}

auto operator==(const Equipment& lhs, const Equipment& rhs) noexcept -> bool {
  return lhs.fleet() == rhs.fleet() && lhs.id() == rhs.id();
}

} // namespace dauercollect::domain
