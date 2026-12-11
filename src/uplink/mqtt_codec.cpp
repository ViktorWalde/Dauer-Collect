#include "dauercollect/uplink/mqtt_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>

namespace dauercollect::uplink {
namespace {

/// Maximo de bytes de um varint de comprimento restante (secao 2.2.3).
constexpr std::size_t max_remaining_length_bytes = 4;

constexpr std::uint8_t continuation_bit = 0x80U;
constexpr std::uint8_t varint_value_mask = 0x7FU;

/// Maior comprimento restante que cabe em quatro bytes de varint (secao 2.2.3).
constexpr std::size_t max_remaining_length = 268'435'455;

/// Maior campo de texto que o prefixo de 16 bits consegue declarar (secao 1.5.3).
constexpr std::size_t max_string_length = 0xFFFF;

/// Cabecalho fixo: tipo nos 4 bits altos, flags nos 4 baixos.
[[nodiscard]] constexpr auto fixed_header(PacketType type, std::uint8_t flags) noexcept
    -> std::uint8_t {
  return static_cast<std::uint8_t>((static_cast<std::uint8_t>(type) << 4U) | flags);
}

/// Campo de tamanho variavel do MQTT: dois bytes de tamanho, big-endian, seguidos dos
/// bytes. E o mesmo formato para topico, identificador de cliente e credenciais.
auto append_string(PacketBytes& packet, std::string_view value) -> void {
  // Sem esta recusa, o `static_cast` abaixo truncava o tamanho em silencio: um topico de
  // 65 536 bytes era declarado com tamanho 0, e o broker lia o proprio topico como o resto
  // do pacote. Achado pelo alvo de fuzz `mqtt_codec`. Quem chama (`publish`) traduz a
  // excecao em falha de entrega, que e o contrato da porta.
  if (value.size() > max_string_length) {
    throw std::length_error{std::format("campo MQTT de {} bytes passa do limite de {}",
                                        value.size(), max_string_length)};
  }

  const auto length = static_cast<std::uint16_t>(value.size());
  packet.push_back(static_cast<std::uint8_t>(length >> 8U));
  packet.push_back(static_cast<std::uint8_t>(length & 0xFFU));

  for (const char character : value) {
    packet.push_back(static_cast<std::uint8_t>(character));
  }
}

/// Junta cabecalho fixo, comprimento restante e corpo em um pacote pronto para o socket.
[[nodiscard]] auto assemble(std::uint8_t header, const PacketBytes& body) -> PacketBytes {
  PacketBytes packet;
  packet.push_back(header);

  const auto length = encode_remaining_length(body.size());
  packet.insert(packet.end(), length.begin(), length.end());
  packet.insert(packet.end(), body.begin(), body.end());

  return packet;
}

/// Confere cabecalho fixo e comprimento de um pacote curto de tamanho conhecido.
[[nodiscard]] auto is_expected_packet(std::span<const std::uint8_t> packet, PacketType type,
                                      std::size_t expected_size) noexcept -> bool {
  if (packet.size() != expected_size) {
    return false;
  }

  // Compara so os 4 bits de tipo: os 4 baixos sao flags, e exigir zero neles rejeitaria
  // pacote valido de broker que use uma flag reservada de forma diferente.
  return (packet[0] >> 4U) == static_cast<std::uint8_t>(type) &&
         packet[1] == static_cast<std::uint8_t>(expected_size - 2);
}

} // namespace

auto encode_remaining_length(std::size_t length) -> PacketBytes {
  // O laco abaixo para em quatro bytes. Acima do teto, o quarto byte saia com o bit de
  // continuacao ligado e o valor truncado: um varint que nenhum decodificador aceita.
  if (length > max_remaining_length) {
    throw std::length_error{
        std::format("comprimento restante {} passa do limite de {}", length, max_remaining_length)};
  }

  PacketBytes encoded;

  // O laco sempre gera pelo menos um byte, inclusive para comprimento zero: PINGREQ e
  // DISCONNECT tem corpo vazio e precisam do byte 0x00 explicito, senao o broker leria o
  // inicio do proximo pacote como se fosse o comprimento deste.
  for (std::size_t index = 0; index < max_remaining_length_bytes; ++index) {
    auto byte = static_cast<std::uint8_t>(length % 128U);
    length /= 128U;

    if (length > 0) {
      byte = static_cast<std::uint8_t>(byte | continuation_bit);
    }

    encoded.push_back(byte);

    if (length == 0) {
      break;
    }
  }

  return encoded;
}

auto decode_remaining_length(std::span<const std::uint8_t> bytes) noexcept
    -> std::optional<RemainingLength> {
  std::size_t value = 0;
  std::size_t multiplier = 1;

  for (std::size_t index = 0; index < bytes.size() && index < max_remaining_length_bytes; ++index) {
    const std::uint8_t byte = bytes[index];
    value += static_cast<std::size_t>(byte & varint_value_mask) * multiplier;

    if ((byte & continuation_bit) == 0U) {
      return RemainingLength{.value = value, .byte_count = index + 1};
    }

    multiplier *= 128U;
  }

  return std::nullopt;
}

auto encode_connect(const ConnectOptions& options) -> PacketBytes {
  PacketBytes body;

  append_string(body, "MQTT");
  body.push_back(4U); // nivel do protocolo: 4 == MQTT 3.1.1

  std::uint8_t flags = 0;

  if (options.clean_session) {
    flags = static_cast<std::uint8_t>(flags | 0x02U);
  }

  if (!options.username.empty()) {
    flags = static_cast<std::uint8_t>(flags | 0x80U);
  }

  // A senha so vai junto com o usuario, como manda a secao 3.1.2.9. Enviar senha sem
  // usuario e pacote malformado, e o broker responde derrubando a conexao sem explicar.
  if (!options.username.empty() && !options.password.empty()) {
    flags = static_cast<std::uint8_t>(flags | 0x40U);
  }

  body.push_back(flags);
  body.push_back(static_cast<std::uint8_t>(options.keep_alive_seconds >> 8U));
  body.push_back(static_cast<std::uint8_t>(options.keep_alive_seconds & 0xFFU));

  append_string(body, options.client_id);

  if (!options.username.empty()) {
    append_string(body, options.username);

    if (!options.password.empty()) {
      append_string(body, options.password);
    }
  }

  return assemble(fixed_header(PacketType::Connect, 0U), body);
}

auto encode_publish(std::string_view topic, std::string_view payload,
                    std::uint16_t packet_identifier) -> PacketBytes {
  PacketBytes body;
  append_string(body, topic);

  // O identificador do pacote so existe em QoS maior que zero; e por ele que o PUBACK
  // diz *qual* mensagem foi confirmada.
  body.push_back(static_cast<std::uint8_t>(packet_identifier >> 8U));
  body.push_back(static_cast<std::uint8_t>(packet_identifier & 0xFFU));

  for (const char character : payload) {
    body.push_back(static_cast<std::uint8_t>(character));
  }

  // Flags 0x02 == QoS 1, sem DUP e sem RETAIN. RETAIN faria o broker guardar a ultima
  // leitura e entrega-la a todo assinante novo, o que em telemetria significa entregar
  // um dado velho como se fosse atual.
  return assemble(fixed_header(PacketType::Publish, 0x02U), body);
}

auto encode_pingreq() -> PacketBytes {
  return assemble(fixed_header(PacketType::Pingreq, 0U), {});
}

auto encode_disconnect() -> PacketBytes {
  return assemble(fixed_header(PacketType::Disconnect, 0U), {});
}

auto decode_connack(std::span<const std::uint8_t> packet) noexcept
    -> std::optional<ConnectReturnCode> {
  if (!is_expected_packet(packet, PacketType::Connack, 4)) {
    return std::nullopt;
  }

  if (packet[3] > static_cast<std::uint8_t>(ConnectReturnCode::NotAuthorized)) {
    return std::nullopt;
  }

  return static_cast<ConnectReturnCode>(packet[3]);
}

auto decode_puback(std::span<const std::uint8_t> packet) noexcept -> std::optional<std::uint16_t> {
  if (!is_expected_packet(packet, PacketType::Puback, 4)) {
    return std::nullopt;
  }

  return static_cast<std::uint16_t>((static_cast<std::uint16_t>(packet[2]) << 8U) | packet[3]);
}

auto is_pingresp(std::span<const std::uint8_t> packet) noexcept -> bool {
  return is_expected_packet(packet, PacketType::Pingresp, 2);
}

} // namespace dauercollect::uplink
