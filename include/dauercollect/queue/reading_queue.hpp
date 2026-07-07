#pragma once

#include "dauercollect/domain/reading.hpp"

#include <cstddef>
#include <optional>

namespace dauercollect::queue {

class ReadingQueue {
public:
  virtual ~ReadingQueue() = default;

  virtual auto push(domain::Reading reading) -> void = 0;
  [[nodiscard]] virtual auto peek() const -> std::optional<domain::Reading> = 0;
  virtual auto ack(const domain::Reading& reading) -> void = 0;
  [[nodiscard]] virtual auto depth() const noexcept -> std::size_t = 0;
};

} // namespace dauercollect::queue
