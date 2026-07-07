#include "dauercollect/domain/equipment.hpp"

#include <utility>

namespace dauercollect::domain {

Equipment::Equipment(std::string fleet, std::string id) : fleet_{std::move(fleet)}, id_{std::move(id)} {}

auto Equipment::fleet() const noexcept -> const std::string&
{
  return fleet_;
}

auto Equipment::id() const noexcept -> const std::string&
{
  return id_;
}

auto Equipment::topic_name() const -> std::string
{
  return fleet_ + "/" + id_;
}

auto operator==(const Equipment& lhs, const Equipment& rhs) noexcept -> bool
{
  return lhs.fleet() == rhs.fleet() && lhs.id() == rhs.id();
}

} // namespace dauercollect::domain
