#pragma once

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"
#include "dauercollect/domain/timestamp.hpp"

#include <chrono>
#include <cstddef>
#include <optional>
#include <vector>

namespace dauercollect::acquisition {

/// Fonte que reproduz uma lista fixa de quadros CAN, sem barramento nenhum.
///
/// E o que permite exercitar o coletor inteiro -- decodificacao, fila, uplink, reinicio
/// -- de forma deterministica e sem hardware. Nao ha relogio interno nem aleatoriedade: o
/// instante de cada leitura vem de um passo fixo a partir de um instante inicial dado, e
/// nao de `now()`. Um teste que dependesse do relogio da maquina falharia de vez em
/// quando, e um teste que falha de vez em quando ensina a ignorar falha.
///
/// Ao chegar ao fim da lista, ou repete do inicio (`repeat`) ou passa a devolver
/// `std::nullopt` para sempre, que e como a porta representa "nada disponivel agora".
class SimulatedReadingSource final : public ReadingSource {
public:
  struct Options final {
    /// Equipamento ao qual toda leitura produzida pertence.
    domain::Equipment equipment;

    /// Quadros a reproduzir, na ordem.
    std::vector<CanFrame> frames;

    /// Instante da primeira leitura.
    domain::Timestamp start;

    /// Intervalo entre quadros consecutivos.
    std::chrono::milliseconds step{100};

    /// Recomecar do inicio ao terminar a lista.
    bool repeat{false};

    /// Entregar os quadros no ritmo de `step`, medido no relogio monotonico.
    ///
    /// Desligado nos testes: com o ritmo ligado, o resultado passaria a depender de
    /// quanto tempo a maquina levou entre duas chamadas, e um teste assim falha de vez em
    /// quando sob carga. Ligado no binario de demonstracao, porque uma fonte sem ritmo
    /// produz mais rapido do que o uplink escoa e o backlog nunca chega a zero -- o
    /// oposto do que um barramento CAN real faz.
    ///
    /// O ritmo usa `steady_clock`, nunca `system_clock`: um ajuste de relogio (NTP,
    /// fuso) nao pode adiantar nem congelar a aquisicao. Ja o carimbo da leitura continua
    /// vindo de `start` e `step`, que e o tempo do dado, nao o da execucao.
    bool paced{false};
  };

  explicit SimulatedReadingSource(Options options);

  [[nodiscard]] auto next_reading() -> std::optional<domain::Reading> override;

  /// Numerador usado para as leituras produzidas, exposto para o replay da fila duravel.
  [[nodiscard]] auto sequences() noexcept -> domain::SequenceGenerator&;

private:
  auto advance() -> void;

  Options options_;
  domain::SequenceGenerator sequences_;

  /// Quadro atual da lista.
  std::size_t frame_index_{0};

  /// Quadros ja entregues desde o inicio, sem reiniciar quando a lista da a volta.
  ///
  /// Separado de `frame_index_` de proposito: com `repeat` ligado, usar o indice para
  /// calcular o instante faria a segunda volta repetir os timestamps da primeira, e o
  /// coletor publicaria leituras novas com hora antiga.
  std::size_t tick_{0};

  /// Sinal atual dentro do quadro: um quadro J1939 carrega varios SPN, e a porta entrega
  /// uma leitura por vez.
  std::size_t signal_index_{0};

  std::vector<DecodedSignal> current_signals_;

  /// Momento a partir do qual o quadro atual pode ser entregue, quando ha ritmo.
  std::chrono::steady_clock::time_point release_at_;

  bool exhausted_{false};
};

} // namespace dauercollect::acquisition
