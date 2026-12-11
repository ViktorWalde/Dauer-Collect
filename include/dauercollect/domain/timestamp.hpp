#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace dauercollect::domain {

/// Instante de aquisicao de uma leitura, na escala do relogio de parede do sistema.
///
/// Nome unico do dominio para o conceito "quando isto foi lido". Existe para que fila,
/// serializacao e uplink falem do mesmo tipo, em vez de repetir
/// `std::chrono::system_clock::time_point` em cada camada.
using Timestamp = std::chrono::system_clock::time_point;

/// Formata um instante em ISO 8601 UTC com milissegundos: `2026-07-07T12:34:56.789Z`.
///
/// Contrato, exigido pelo payload MQTT:
/// - sempre UTC, nunca o fuso local da maquina;
/// - exatamente tres digitos de milissegundo, com zero a esquerda;
/// - resolucao abaixo de milissegundo e truncada, nunca arredondada, para que o instante
///   formatado jamais seja posterior ao instante da aquisicao.
[[nodiscard]] auto format_iso8601_utc(Timestamp timestamp) -> std::string;

/// Le de volta o formato produzido por `format_iso8601_utc`.
///
/// Existe para a fila duravel: reiniciar o processo significa reconstruir leituras a
/// partir do que esta em disco, e um timestamp que nao volta identico faria a releitura
/// mentir sobre o instante da aquisicao. Aceita apenas o formato exato do contrato
/// (`YYYY-MM-DDThh:mm:ss.mmmZ`); qualquer outra coisa e registro corrompido, e a resposta
/// e `std::nullopt` em vez de excecao, porque disco corrompido e dado esperado.
///
/// Tambem recusa instante bem escrito que `Timestamp` nao representa. Na libstdc++ o
/// `system_clock` conta nanossegundos em 64 bits, o que cobre so de 1677-09-21 a
/// 2262-04-11; converter `0000-01-01` sem conferir e estouro de inteiro com sinal.
[[nodiscard]] auto parse_iso8601_utc(std::string_view text) -> std::optional<Timestamp>;

} // namespace dauercollect::domain
