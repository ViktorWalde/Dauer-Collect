#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dauercollect::uplink {

/// Bytes de um pacote MQTT.
using PacketBytes = std::vector<std::uint8_t>;

/// Tipos de pacote MQTT 3.1.1 usados por um publicador.
///
/// Um coletor so publica: nao assina topico, nao recebe mensagem. Isso reduz o protocolo
/// necessario a CONNECT/CONNACK, PUBLISH/PUBACK, PINGREQ/PINGRESP e DISCONNECT -- pequeno
/// o bastante para ser implementado e testado byte a byte, e e por isso que este projeto
/// nao arrasta uma biblioteca de MQTT inteira para dentro.
enum class PacketType : std::uint8_t {
  Connect = 1,
  Connack = 2,
  Publish = 3,
  Puback = 4,
  Pingreq = 12,
  Pingresp = 13,
  Disconnect = 14,
};

/// Codigo de retorno do CONNACK, conforme a secao 3.2.2.3 da especificacao 3.1.1.
enum class ConnectReturnCode : std::uint8_t {
  Accepted = 0,
  UnacceptableProtocolVersion = 1,
  IdentifierRejected = 2,
  ServerUnavailable = 3,
  BadCredentials = 4,
  NotAuthorized = 5,
};

/// Parametros do CONNECT.
struct ConnectOptions final {
  /// Identificador do cliente. O broker usa para reconhecer a mesma sessao.
  std::string client_id;

  /// Segundos ate o broker considerar o cliente morto sem trafego.
  std::uint16_t keep_alive_seconds{60};

  /// Sessao limpa. Ligado por padrao: a durabilidade deste projeto mora na fila em disco,
  /// nao na sessao do broker. Depender do broker guardar estado por nos criaria uma
  /// segunda fonte de verdade justamente para o dado que a primeira ja garante.
  bool clean_session{true};

  std::string username;
  std::string password;
};

/// Comprimento restante em varint MQTT: 7 bits de dado por byte, bit 8 como continuacao.
///
/// Codifica ate 268 435 455 bytes em no maximo quatro bytes. Errar essa codificacao e o
/// modo classico de um cliente MQTT escrito a mao funcionar em teste e falhar em campo:
/// payloads pequenos cabem em um byte e escondem o bug ate a primeira mensagem com mais
/// de 127 bytes.
///
/// Lanca `std::length_error` acima do teto: quatro bytes nao comportam o valor, e
/// codifica-lo assim mesmo produziria um varint que nenhum broker consegue ler.
[[nodiscard]] auto encode_remaining_length(std::size_t length) -> PacketBytes;

/// Resultado de decodificar um comprimento restante.
struct RemainingLength final {
  std::size_t value{0};

  /// Bytes consumidos pelo proprio varint (1 a 4).
  std::size_t byte_count{0};
};

/// Le o comprimento restante a partir de `bytes`.
///
/// Vazio quando ainda faltam bytes para o varint terminar, ou quando ele passa de quatro
/// bytes -- o que a especificacao trata como pacote malformado, nao como numero grande.
[[nodiscard]] auto decode_remaining_length(std::span<const std::uint8_t> bytes) noexcept
    -> std::optional<RemainingLength>;

/// Monta o pacote CONNECT.
///
/// Lanca `std::length_error` se identificador, usuario ou senha passarem de 65 535 bytes,
/// o maximo que o prefixo de tamanho de 16 bits do MQTT consegue declarar.
[[nodiscard]] auto encode_connect(const ConnectOptions& options) -> PacketBytes;

/// Monta um PUBLISH com QoS 1.
///
/// QoS 1 e o unico nivel coerente com o resto do desenho: QoS 0 nao confirma nada, e sem
/// confirmacao o `ack` da fila nao teria em que se basear; QoS 2 acrescentaria duas
/// viagens de rede para eliminar duplicata que o consumidor ja resolve por sequencia.
///
/// Lanca `std::length_error` se o topico passar de 65 535 bytes ou o pacote inteiro passar
/// do teto do comprimento restante.
[[nodiscard]] auto encode_publish(std::string_view topic, std::string_view payload,
                                  std::uint16_t packet_identifier) -> PacketBytes;

[[nodiscard]] auto encode_pingreq() -> PacketBytes;
[[nodiscard]] auto encode_disconnect() -> PacketBytes;

/// Le o codigo de retorno de um CONNACK completo; vazio se o pacote nao for um CONNACK.
[[nodiscard]] auto decode_connack(std::span<const std::uint8_t> packet) noexcept
    -> std::optional<ConnectReturnCode>;

/// Le o identificador confirmado por um PUBACK; vazio se o pacote nao for um PUBACK.
[[nodiscard]] auto decode_puback(std::span<const std::uint8_t> packet) noexcept
    -> std::optional<std::uint16_t>;

/// Verdadeiro quando o pacote e um PINGRESP completo.
///
/// Devolve `bool` e nao `optional` porque um PINGRESP nao carrega dado nenhum: a unica
/// informacao e a propria chegada, que responde "a conexao ainda esta viva".
[[nodiscard]] auto is_pingresp(std::span<const std::uint8_t> packet) noexcept -> bool;

} // namespace dauercollect::uplink
