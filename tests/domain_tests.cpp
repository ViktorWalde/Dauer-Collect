#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

auto expect(bool condition, std::string_view message) -> void {
  if (!condition) {
    std::cerr << "falha: " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}

auto equipment_keeps_identity() -> void {
  const dauercollect::domain::Equipment equipment{"fazenda-norte", "colheitadeira-01"};

  expect(equipment.fleet() == "fazenda-norte", "fleet deve ser preservada");
  expect(equipment.id() == "colheitadeira-01", "id deve ser preservado");
  expect(equipment.topic_name() == "fazenda-norte/colheitadeira-01",
         "topic_name deve compor fleet/id");
}

auto equipment_rejects_invalid_identity() -> void {
  using dauercollect::domain::Equipment;

  auto rejected_empty_id = false;
  try {
    const Equipment invalid{"fazenda-norte", ""};
    static_cast<void>(invalid);
  } catch (const std::invalid_argument&) {
    rejected_empty_id = true;
  }
  expect(rejected_empty_id, "equipment deve rejeitar id vazio");

  auto rejected_topic_separator = false;
  try {
    const Equipment invalid{"fazenda/norte", "colheitadeira-01"};
    static_cast<void>(invalid);
  } catch (const std::invalid_argument&) {
    rejected_topic_separator = true;
  }
  expect(rejected_topic_separator, "equipment deve rejeitar separador de topico");
}

auto reading_keeps_acquisition_data() -> void {
  using dauercollect::domain::Equipment;
  using dauercollect::domain::Reading;
  using dauercollect::domain::Spn;

  const auto timestamp = std::chrono::system_clock::time_point{std::chrono::seconds{10}};
  const Reading reading{Equipment{"fazenda-norte", "colheitadeira-01"}, Spn{190U}, 1234U, timestamp,
                        42U};

  expect(reading.equipment() == Equipment{"fazenda-norte", "colheitadeira-01"},
         "equipment deve ser preservado");
  expect(reading.spn() == Spn{190U}, "spn deve ser preservado");
  expect(reading.raw_value() == 1234U, "valor bruto deve ser preservado");
  expect(reading.timestamp() == timestamp, "timestamp de aquisicao deve ser preservado");
  expect(reading.sequence() == 42U, "sequencia deve ser preservada");
  expect(reading.mqtt_topic() == "dauer/fazenda-norte/colheitadeira-01",
         "topico MQTT deve seguir contrato");
}

} // namespace

auto main() -> int {
  equipment_keeps_identity();
  equipment_rejects_invalid_identity();
  reading_keeps_acquisition_data();

  return EXIT_SUCCESS;
}
