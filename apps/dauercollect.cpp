#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"

#include <chrono>
#include <iostream>

auto main() -> int {
  using dauercollect::domain::Equipment;
  using dauercollect::domain::Reading;
  using dauercollect::domain::Spn;

  const Reading reading{
      Equipment{"fazenda-norte", "colheitadeira-01"},
      Spn{190U},
      1234U,
      std::chrono::system_clock::now(),
      42U,
  };

  std::cout << "topic=" << reading.mqtt_topic() << " spn=" << reading.spn().value()
            << " raw_value=" << reading.raw_value() << " sequence=" << reading.sequence() << '\n';

  return 0;
}
