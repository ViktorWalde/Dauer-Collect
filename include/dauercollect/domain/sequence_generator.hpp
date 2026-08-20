#pragma once

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"

#include <map>
#include <optional>

namespace dauercollect::domain {

/// Numerador de leituras, monotonico e independente por equipamento.
///
/// A entrega e ao-menos-uma-vez: o consumidor tolera duplicata, mas so consegue
/// descarta-la se cada leitura de um equipamento tiver um numero que nunca se repete e
/// nunca anda para tras. Contadores separados por equipamento evitam que uma maquina
/// silenciosa crie buracos na numeracao de outra.
///
/// A primeira sequencia emitida e 1; zero fica reservado para "nenhuma sequencia ainda",
/// o que deixa `last_issued()` distinguir "nunca emitiu" sem valor sentinela ambiguo.
///
/// Nao e seguro para uso concorrente: um numerador por thread de aquisicao, ou protecao
/// externa. A alternativa (atomico por equipamento) pagaria sincronizacao em todo ponto
/// para um caso que o desenho de uma thread por fonte nao produz.
class SequenceGenerator final {
public:
  /// Proxima sequencia deste equipamento, sempre maior que todas ja emitidas ou vistas.
  [[nodiscard]] auto next(const Equipment& equipment) -> Reading::Sequence;

  /// Registra uma sequencia ja usada, elevando a marca d'agua se ela for maior.
  ///
  /// E o que torna o reinicio seguro: ao reabrir a fila duravel, as leituras pendentes
  /// gravadas antes da queda passam por aqui, e o processo novo continua a numeracao de
  /// onde o anterior parou. Sem isso, reiniciar reemitiria sequencias ja publicadas, e
  /// o consumidor descartaria leituras novas achando que sao duplicatas.
  auto observe(const Equipment& equipment, Reading::Sequence sequence) -> void;

  /// Ultima sequencia emitida ou vista para este equipamento; vazio se nunca houve uma.
  [[nodiscard]] auto last_issued(const Equipment& equipment) const
      -> std::optional<Reading::Sequence>;

private:
  std::map<Equipment, Reading::Sequence> last_by_equipment_;
};

} // namespace dauercollect::domain
