#pragma once

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/acquisition/reading_source.hpp"
#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"

#include <cstddef>
#include <deque>
#include <optional>
#include <string>

namespace dauercollect::acquisition {

/// Adaptador de aquisicao sobre SocketCAN (`AF_CAN` / `CAN_RAW`).
///
/// Le quadros crus e os decodifica com `j1939.hpp`, em vez de usar o stack `can-j1939` do
/// kernel. A troca e consciente: o stack do kernel resolveria transporte multi-quadro e
/// enderecamento, que este coletor nao precisa para PGN de difusao de 8 bytes, e em
/// compensacao esconderia justamente a parte que importa entender e demonstrar -- como o
/// identificador de 29 bits vira PGN e como os SPN saem dos bytes.
///
/// O socket e sempre nao bloqueante: a porta promete "a proxima leitura, *se houver*", e
/// uma leitura bloqueante impediria o mesmo laco de escoar a fila enquanto o barramento
/// estivesse quieto.
class SocketCanReadingSource final : public ReadingSource {
public:
  struct Options final {
    /// Interface de rede CAN (`can0` em campo, `vcan0` em bancada).
    std::string interface_name;

    /// Equipamento ao qual as leituras deste barramento pertencem.
    domain::Equipment equipment;

    /// Quantos quadros ler do socket por chamada a `next_reading` quando o buffer interno
    /// esvazia. Limita o tempo gasto em aquisicao dentro de um ciclo.
    std::size_t frames_per_batch{64};
  };

  /// Abre e vincula o socket. Lanca `std::runtime_error` se a interface nao existir ou
  /// se o socket nao puder ser configurado -- sem barramento nao ha o que coletar, e
  /// seguir em silencio produziria um coletor que nunca coleta e nunca reclama.
  explicit SocketCanReadingSource(Options options);

  SocketCanReadingSource(const SocketCanReadingSource&) = delete;
  SocketCanReadingSource(SocketCanReadingSource&&) = delete;
  auto operator=(const SocketCanReadingSource&) -> SocketCanReadingSource& = delete;
  auto operator=(SocketCanReadingSource&&) -> SocketCanReadingSource& = delete;
  ~SocketCanReadingSource() override;

  [[nodiscard]] auto next_reading() -> std::optional<domain::Reading> override;

  /// Numerador em uso, para realimentar a marca d'agua vinda da fila duravel.
  [[nodiscard]] auto sequences() noexcept -> domain::SequenceGenerator&;

  /// Quadros lidos cujo PGN este projeto nao decodifica. Util para diagnostico de campo:
  /// numero alto com zero leituras significa barramento vivo e tabela de PGN incompleta,
  /// que e um problema muito diferente de cabo solto.
  [[nodiscard]] auto ignored_frames() const noexcept -> std::size_t;

private:
  auto fill_buffer() -> void;

  Options options_;
  int descriptor_{-1};
  domain::SequenceGenerator sequences_;
  std::deque<DecodedSignal> ready_;
  std::size_t ignored_frames_{0};
};

} // namespace dauercollect::acquisition
