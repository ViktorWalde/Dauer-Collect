#pragma once

#include "dauercollect/domain/reading.hpp"

#include <optional>

namespace dauercollect::acquisition {

class ReadingSource {
public:
  virtual ~ReadingSource() = default;

  [[nodiscard]] virtual auto next_reading() -> std::optional<domain::Reading> = 0;
};

} // namespace dauercollect::acquisition
