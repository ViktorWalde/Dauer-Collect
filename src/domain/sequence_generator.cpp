#include "dauercollect/domain/sequence_generator.hpp"

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"

#include <algorithm>
#include <optional>

namespace dauercollect::domain {

auto SequenceGenerator::next(const Equipment& equipment) -> Reading::Sequence {
  // operator[] insere zero quando o equipamento aparece pela primeira vez, entao o
  // pre-incremento entrega 1 no primeiro uso sem um caso especial de "primeira vez".
  return ++last_by_equipment_[equipment];
}

auto SequenceGenerator::observe(const Equipment& equipment, Reading::Sequence sequence) -> void {
  auto& last = last_by_equipment_[equipment];

  // Maximo, nao atribuicao: replay de fila e reordenavel, e uma sequencia antiga
  // chegando depois de uma recente nao pode fazer o contador andar para tras.
  last = std::max(last, sequence);
}

auto SequenceGenerator::last_issued(const Equipment& equipment) const
    -> std::optional<Reading::Sequence> {
  const auto found = last_by_equipment_.find(equipment);

  if (found == last_by_equipment_.end() || found->second == 0) {
    return std::nullopt;
  }

  return found->second;
}

} // namespace dauercollect::domain
