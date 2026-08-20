#pragma once

#include "dauercollect/domain/spn.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace dauercollect::acquisition {

/// Quadro CAN cru, ja separado da struct do kernel.
///
/// Copiar para um tipo proprio custa oito bytes e paga: a decodificacao inteira passa a
/// ser testavel sem socket, sem interface `vcan` e sem privilegio, e o unico codigo que
/// conhece `<linux/can.h>` fica no adaptador.
struct CanFrame final {
  /// Identificador de 29 bits (J1939 usa sempre quadro estendido).
  std::uint32_t identifier{0};

  std::array<std::uint8_t, 8> data{};

  /// Bytes validos em `data`; J1939 usa 8 nos PGN suportados aqui.
  std::size_t length{0};
};

/// Campos do identificador J1939, na ordem em que aparecem nos 29 bits.
struct J1939Header final {
  /// 0 (mais urgente) a 7. Nao afeta o significado do dado, so a arbitragem no barramento.
  std::uint8_t priority{0};

  /// Parameter Group Number: o que identifica *qual* conjunto de parametros vem no quadro.
  std::uint32_t parameter_group_number{0};

  /// Endereco do no que transmitiu (motor, transmissao, painel).
  std::uint8_t source_address{0};

  /// Destino, quando o PGN e enderecado (PDU1); vazio quando e difusao (PDU2).
  std::optional<std::uint8_t> destination_address;
};

/// Um sinal decodificado: qual parametro, e o valor bruto lido do quadro.
///
/// Nao ha escala nem unidade aqui, por decisao de dominio: `raw_value` e exatamente o que
/// o barramento transmitiu. Converter para rpm ou grau Celsius e responsabilidade de quem
/// consome, e faze-lo aqui perderia informacao de forma irreversivel.
struct DecodedSignal final {
  domain::Spn spn{0U};
  std::uint64_t raw_value{0};
};

/// Onde um SPN mora dentro dos oito bytes de um PGN.
struct SpnField final {
  domain::Spn spn{0U};

  /// Deslocamento em bytes a partir do inicio dos dados (SPN alinhado a byte).
  std::size_t byte_offset{0};

  /// Largura em bytes, lida em little-endian, como manda a J1939.
  std::size_t byte_length{1};

  /// Nome curto do parametro, para log e diagnostico.
  std::string_view name;
};

/// Um PGN suportado e os SPN que este projeto extrai dele.
struct PgnDefinition final {
  std::uint32_t parameter_group_number{0};
  std::string_view name;
  std::span<const SpnField> fields;
};

/// Separa os campos do identificador de 29 bits.
///
/// A regra que engana quem le a especificacao rapido: quando o campo PDU Format e menor
/// que 240, o quadro e enderecado e o byte seguinte e o *destino*, nao parte do PGN;
/// a partir de 240 e difusao e o mesmo byte entra no PGN. Incluir o destino no PGN faria
/// cada par de nos parecer um grupo de parametros diferente.
[[nodiscard]] auto decode_header(std::uint32_t identifier) noexcept -> J1939Header;

/// Definicao de um PGN suportado, ou vazio se este projeto nao decodifica esse grupo.
[[nodiscard]] auto find_pgn_definition(std::uint32_t parameter_group_number) noexcept
    -> std::optional<PgnDefinition>;

/// Todos os PGN que este projeto sabe decodificar.
[[nodiscard]] auto supported_pgns() noexcept -> std::span<const PgnDefinition>;

/// Le o valor bruto de um campo, em little-endian.
///
/// Devolve vazio quando o campo nao cabe no quadro ou quando o proprio barramento marcou
/// o parametro como indisponivel ou em erro. A J1939 reserva o topo da faixa para isso:
/// byte mais significativo `0xFF` significa "nao disponivel" e `0xFE` significa "erro do
/// sensor". Publicar esses codigos como medida enviaria 255 graus de temperatura para o
/// broker toda vez que um sensor faltasse.
[[nodiscard]] auto read_field(std::span<const std::uint8_t> data, const SpnField& field) noexcept
    -> std::optional<std::uint64_t>;

/// Decodifica um quadro inteiro nos sinais que ele carrega.
///
/// Quadro de PGN desconhecido devolve lista vazia, e nao erro: um barramento real tem
/// dezenas de grupos que este coletor nao acompanha, e tratar cada um como falha encheria
/// o log de ruido sem nenhuma acao possivel do outro lado.
[[nodiscard]] auto decode_frame(const CanFrame& frame) -> std::vector<DecodedSignal>;

} // namespace dauercollect::acquisition
