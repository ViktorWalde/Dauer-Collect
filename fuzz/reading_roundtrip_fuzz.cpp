// Alvo: ida e volta de uma `Reading` arbitraria pelo journal e do instante pelo ISO 8601.
//
// Direcao oposta a `journal_record_fuzz`: la o fuzzer escreve texto e o leitor julga; aqui o
// fuzzer monta leituras validas do dominio e exige que a fila consiga le-las de volta. E a
// forma executavel do invariante 1 -- toda leitura aceita precisa voltar do disco -- no
// nivel do formato: uma leitura que se grava mas nao se le seria cortada no replay junto
// com tudo o que viesse depois dela.
//
// Propriedades:
//   1. parse_journal_record(to_journal_record(r)) == r, para todo r do contrato;
//   2. texto aceito por parse_iso8601_utc e exatamente o que format_iso8601_utc escreveria
//      (o leitor nao aceita grafia alternativa);
//   3. format_iso8601_utc e parse_iso8601_utc sao inversos no intervalo do contrato.
//
// Contrato do instante: milissegundo inteiro dentro do que `Timestamp` representa. Na
// libstdc++ o `system_clock` conta nanossegundos em 64 bits, de 1677-09-21 a 2262-04-11;
// fora disso `parse_iso8601_utc` precisa recusar (era estouro com sinal antes da correcao).

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"
#include "dauercollect/serialization/reading_json.hpp"
#include "support/fuzz_input.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;
using dauercollect::fuzzing::require_value;

namespace {

constexpr std::string_view identity_alphabet =
    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-";

/// Parte de identidade sempre valida: os bytes de entrada escolhem letras do alfabeto.
[[nodiscard]] auto take_identity(FuzzInput& input) -> std::string {
  auto raw = input.take_short_string(64);
  std::string identity;

  for (const char character : raw) {
    identity.push_back(
        identity_alphabet[static_cast<unsigned char>(character) % identity_alphabet.size()]);
  }

  return identity.empty() ? std::string{"x"} : identity;
}

/// Milissegundos desde a epoch para os limites do contrato.
[[nodiscard]] auto contract_bounds() -> std::array<std::int64_t, 2> {
  using dauercollect::domain::Timestamp;
  const auto first = std::chrono::ceil<std::chrono::milliseconds>(Timestamp::min());
  const auto last = std::chrono::floor<std::chrono::milliseconds>(Timestamp::max());
  return {first.time_since_epoch().count(), last.time_since_epoch().count()};
}

[[nodiscard]] auto take_contract_timestamp(FuzzInput& input) -> dauercollect::domain::Timestamp {
  static const auto bounds = contract_bounds();
  const auto span = static_cast<std::uint64_t>(bounds[1] - bounds[0]) + 1U;
  const auto offset = static_cast<std::int64_t>(input.take_integral<std::uint64_t>() % span);
  return dauercollect::domain::Timestamp{std::chrono::milliseconds{bounds[0] + offset}};
}

auto check_text_is_canonical(std::string_view text) -> void {
  const auto parsed = dauercollect::domain::parse_iso8601_utc(text);

  if (parsed.has_value()) {
    require(dauercollect::domain::format_iso8601_utc(*parsed) == text,
            "parse_iso8601_utc so pode aceitar a grafia que format_iso8601_utc produz");
  }
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): nome fixado pela interface do libFuzzer.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  FuzzInput input{std::span{data, size}};

  const dauercollect::domain::Equipment equipment{take_identity(input), take_identity(input)};
  const dauercollect::domain::Spn spn{input.take_integral<std::uint32_t>()};
  const auto raw_value = input.take_integral<std::uint64_t>();
  const auto timestamp = take_contract_timestamp(input);
  const auto sequence = input.take_integral<std::uint64_t>();

  const auto formatted = dauercollect::domain::format_iso8601_utc(timestamp);
  const auto reparsed_time = dauercollect::domain::parse_iso8601_utc(formatted);
  require(reparsed_time.has_value() && *reparsed_time == timestamp,
          "instante do contrato precisa voltar identico do ISO 8601");

  const dauercollect::domain::Reading reading{equipment, spn, raw_value, timestamp, sequence};
  const auto record = dauercollect::serialization::to_journal_record(reading);
  const auto restored = dauercollect::serialization::parse_journal_record(record);
  const auto& reread =
      require_value(restored, "leitura do contrato gravada no journal precisa ser relida");
  require(reread == reading, "leitura relida do journal precisa ser identica a gravada");

  // O resto da entrada vira texto livre para o leitor de instante: exercita a recusa de
  // grafias alternativas com bytes que o fuzzer escolhe.
  check_text_is_canonical(input.take_remaining_string());
  return 0;
}
