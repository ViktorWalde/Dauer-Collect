// Alvo: decodificacao J1939 (`decode_header`, `decode_frame`).
//
// O barramento e entrada nao confiavel: qualquer no pode mandar qualquer identificador e
// qualquer comprimento. Propriedades:
//   1. o cabecalho respeita a largura dos campos (prioridade 3 bits, PGN 18 bits);
//   2. PDU1 (PF < 240) tem destino e PGN com byte baixo zero; PDU2 nao tem destino e o
//      byte baixo do PGN e o PDU Specific;
//   3. todo sinal decodificado pertence a definicao do PGN do quadro, aparece no maximo
//      uma vez, cabe no tamanho do campo e nunca e um marcador 0xFF/0xFE;
//   4. campo que passa do comprimento declarado do quadro nao vira sinal.

#include "dauercollect/acquisition/j1939.hpp"
#include "support/fuzz_input.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>

using dauercollect::acquisition::CanFrame;
using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;

namespace {

constexpr std::uint32_t pdu2_threshold = 240U;

auto check_header(std::uint32_t identifier) -> void {
  const auto header = dauercollect::acquisition::decode_header(identifier);
  const auto bits = identifier & 0x1FFFFFFFU;
  const auto pdu_format = (bits >> 16U) & 0xFFU;
  const auto pdu_specific = (bits >> 8U) & 0xFFU;

  require(header.priority <= 7U, "prioridade tem 3 bits");
  require(header.parameter_group_number <= 0x3FFFFU, "PGN tem 18 bits");
  require(header.source_address == (bits & 0xFFU), "origem e o byte baixo do identificador");

  if (pdu_format < pdu2_threshold) {
    require(header.destination_address.has_value() && *header.destination_address == pdu_specific,
            "PDU1 carrega destino no PDU Specific");
    require((header.parameter_group_number & 0xFFU) == 0U, "PGN de PDU1 nao inclui o destino");
  } else {
    require(!header.destination_address.has_value(), "PDU2 e difusao, sem destino");
    require((header.parameter_group_number & 0xFFU) == pdu_specific,
            "PGN de PDU2 inclui o PDU Specific");
  }
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): nome fixado pela interface do libFuzzer.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  FuzzInput input{std::span{data, size}};

  CanFrame frame;
  frame.identifier = input.take_integral<std::uint32_t>();
  frame.length = input.take_integral<std::uint8_t>(); // de proposito acima de 8 as vezes

  const auto payload = input.take_bytes(frame.data.size());
  std::ranges::copy(payload, frame.data.begin());

  check_header(frame.identifier);

  const auto header = dauercollect::acquisition::decode_header(frame.identifier);
  const auto definition =
      dauercollect::acquisition::find_pgn_definition(header.parameter_group_number);
  const auto signals = dauercollect::acquisition::decode_frame(frame);

  if (!definition.has_value()) {
    require(signals.empty(), "PGN desconhecido nao produz sinal");
    return 0;
  }

  const auto visible_length = std::min(frame.length, frame.data.size());
  std::set<std::uint32_t> seen;

  for (const auto& signal : signals) {
    const auto field = std::ranges::find_if(
        definition->fields, [&](const auto& candidate) { return candidate.spn == signal.spn; });

    require(field != definition->fields.end(), "sinal precisa pertencer ao PGN do quadro");
    require(seen.insert(signal.spn.value()).second, "cada SPN aparece no maximo uma vez");
    require(field->byte_offset + field->byte_length <= visible_length,
            "campo alem do comprimento do quadro nao vira sinal");

    const auto bits = 8U * field->byte_length;
    require(bits >= 64U || signal.raw_value < (std::uint64_t{1} << bits),
            "valor bruto cabe na largura do campo");

    const auto most_significant = signal.raw_value >> (bits - 8U);
    require(most_significant != 0xFFU && most_significant != 0xFEU,
            "marcadores de nao disponivel e erro nao viram medida");
  }

  return 0;
}
