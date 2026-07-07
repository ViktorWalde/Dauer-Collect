#pragma once

#include "dauercollect/domain/reading.hpp"

namespace dauercollect::uplink {

class ReadingPublisher {
public:
  virtual ~ReadingPublisher() = default;

  [[nodiscard]] virtual auto publish(const domain::Reading& reading) -> bool = 0;
};

} // namespace dauercollect::uplink
