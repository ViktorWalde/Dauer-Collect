// Alvo: leitor do registro JSON da fila (`parse_journal_record`).
//
// O leitor recebe o que estiver no disco depois de uma queda, entao qualquer sequencia de
// bytes e entrada legitima. Propriedades:
//   1. nunca lanca nem trava: registro ruim vira `nullopt`;
//   2. registro aceito sobrevive a ida e volta pelo formato canonico, com a mesma leitura;
//   3. o formato canonico e ponto fixo: reescrever o que foi relido nao muda um byte.
//
// A 3 e a que importa para a compactacao: ela reescreve o journal a partir do que leu, e um
// formato que derivasse a cada volta mudaria o CRC das linhas sem que nada tivesse mudado.

#include "dauercollect/serialization/reading_json.hpp"
#include "support/fuzz_input.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;
using dauercollect::fuzzing::require_value;

// NOLINTNEXTLINE(readability-identifier-naming): nome fixado pela interface do libFuzzer.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  const auto text = FuzzInput::as_string(std::span{data, size});
  const auto parsed = dauercollect::serialization::parse_journal_record(text);

  if (!parsed.has_value()) {
    return 0;
  }

  const auto canonical = dauercollect::serialization::to_journal_record(*parsed);
  const auto reparsed = dauercollect::serialization::parse_journal_record(canonical);

  const auto& again =
      require_value(reparsed, "registro aceito precisa ser aceito de novo na forma canonica");
  require(again == *parsed, "ida e volta pelo formato canonico precisa devolver a mesma leitura");
  require(dauercollect::serialization::to_journal_record(again) == canonical,
          "o formato canonico precisa ser ponto fixo");

  // O payload MQTT sai da mesma leitura; nao pode lancar para nada que o leitor aceitou.
  static_cast<void>(dauercollect::serialization::to_mqtt_payload(*parsed));
  return 0;
}
