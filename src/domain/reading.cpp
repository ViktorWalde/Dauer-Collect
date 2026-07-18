#include "dauercollect/domain/reading.hpp"

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/spn.hpp"

#include <string>
#include <utility>

namespace dauercollect::domain {

Reading::Reading(Equipment equipment, Spn spn, RawValue raw_value, Timestamp timestamp,
                 Sequence sequence)
    : equipment_{std::move(equipment)}, spn_{spn}, raw_value_{raw_value}, timestamp_{timestamp},
      sequence_{sequence} {}

auto Reading::equipment() const noexcept -> const Equipment& {
  return equipment_;
}

auto Reading::spn() const noexcept -> Spn {
  return spn_;
}

auto Reading::raw_value() const noexcept -> RawValue {
  return raw_value_;
}

auto Reading::timestamp() const noexcept -> Timestamp {
  return timestamp_;
}

auto Reading::sequence() const noexcept -> Sequence {
  return sequence_;
}

auto Reading::mqtt_topic() const -> std::string {
  return "dauer/" + equipment_.topic_name();
}

} // namespace dauercollect::domain
