#pragma once

#include "dauercollect/domain/reading.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace dauercollect::serialization {

/// Payload JSON publicado no broker, conforme o contrato de uplink.
///
/// Contem apenas `spn`, `raw_value`, `timestamp` e `sequence`: a identidade do
/// equipamento ja e o topico (`dauer/{fleet}/{equipment}`), e repeti-la no corpo criaria
/// duas fontes de verdade que podem divergir.
[[nodiscard]] auto to_mqtt_payload(const domain::Reading& reading) -> std::string;

/// Registro de uma linha da fila duravel.
///
/// Diferente do payload, precisa da identidade: em disco nao existe topico para carregar
/// essa informacao, e sem ela o processo reiniciado nao saberia para onde publicar o que
/// ficou pendente.
[[nodiscard]] auto to_journal_record(const domain::Reading& reading) -> std::string;

/// Reconstroi a leitura gravada por `to_journal_record`.
///
/// Deliberadamente um leitor do formato proprio, e nao um parser JSON de proposito geral:
/// aceita espaco em branco e ordem de chaves livre, mas rejeita tudo que este projeto
/// nunca escreve (escapes, aninhamento, numero fracionario, chave repetida ou faltando).
/// Registro fora do formato e dado corrompido em disco, nao erro de programacao, entao a
/// resposta e `std::nullopt`; cabe a fila decidir o que fazer com a linha ruim.
[[nodiscard]] auto parse_journal_record(std::string_view record) -> std::optional<domain::Reading>;

} // namespace dauercollect::serialization
