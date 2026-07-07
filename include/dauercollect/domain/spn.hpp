#pragma once

#include <cstdint>

namespace dauercollect::domain {

class Spn final {
public:
  using Value = std::uint32_t;

  explicit constexpr Spn(Value value) noexcept : value_{value} {}

  [[nodiscard]] constexpr auto value() const noexcept -> Value { return value_; }

private:
  Value value_;
};

[[nodiscard]] constexpr auto operator==(Spn lhs, Spn rhs) noexcept -> bool
{
  return lhs.value() == rhs.value();
}

} // namespace dauercollect::domain
