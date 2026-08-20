#include "dauercollect/acquisition/simulated_reading_source.hpp"

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>

namespace dauercollect::acquisition {

SimulatedReadingSource::SimulatedReadingSource(Options options) : options_{std::move(options)} {
  // Uma lista em que nenhum quadro rende sinal e indistinguivel de uma lista vazia -- e
  // com `repeat` ligado, procurar o proximo sinal nela giraria para sempre. Decidir isso
  // uma vez, na construcao, mantem `next_reading` incapaz de travar.
  const bool has_any_signal = std::ranges::any_of(
      options_.frames, [](const CanFrame& frame) { return !decode_frame(frame).empty(); });

  if (!has_any_signal) {
    exhausted_ = true;
    return;
  }

  release_at_ = std::chrono::steady_clock::now();
  current_signals_ = decode_frame(options_.frames.front());
}

auto SimulatedReadingSource::next_reading() -> std::optional<domain::Reading> {
  // Um quadro pode nao render sinal nenhum (PGN nao suportado, ou todos os campos
  // marcados como indisponiveis). Avancar em laco, em vez de devolver `nullopt`, evita
  // que um quadro desses pareca "fim da fonte" e interrompa a leitura dos seguintes.
  while (!exhausted_ && signal_index_ >= current_signals_.size()) {
    advance();
  }

  if (exhausted_) {
    return std::nullopt;
  }

  // O ritmo vale por quadro, e nao por sinal: um quadro CAN chega inteiro no barramento,
  // com todos os seus SPN de uma vez. Espacar sinal a sinal inventaria um atraso que o
  // protocolo nao tem.
  if (options_.paced && signal_index_ == 0 && std::chrono::steady_clock::now() < release_at_) {
    return std::nullopt;
  }

  const auto& signal = current_signals_[signal_index_];
  const auto timestamp = options_.start + (options_.step * static_cast<std::int64_t>(tick_));

  ++signal_index_;

  return domain::Reading{
      options_.equipment,
      signal.spn,
      signal.raw_value,
      timestamp,
      sequences_.next(options_.equipment),
  };
}

auto SimulatedReadingSource::sequences() noexcept -> domain::SequenceGenerator& {
  return sequences_;
}

auto SimulatedReadingSource::advance() -> void {
  ++frame_index_;
  ++tick_;

  if (frame_index_ >= options_.frames.size()) {
    if (!options_.repeat) {
      exhausted_ = true;
      return;
    }

    frame_index_ = 0;
  }

  signal_index_ = 0;
  release_at_ = std::chrono::steady_clock::now() + options_.step;
  current_signals_ = decode_frame(options_.frames[frame_index_]);
}

} // namespace dauercollect::acquisition
