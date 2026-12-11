// Alvo: codec MQTT 3.1.1 (`mqtt_codec.hpp`).
//
// Duas metades. Os decodificadores recebem bytes do broker, que e rede e portanto entrada
// nao confiavel; os codificadores recebem dado do proprio coletor, e o risco ali e outro:
// emitir um pacote cujos campos de tamanho mentem sobre o conteudo. O broker leria o resto
// do fluxo deslocado, e o defeito apareceria como "broker derrubou a conexao" sem pista.
//
// Propriedades:
//   1. decodificadores nunca leem fora da entrada e so aceitam o formato exato;
//   2. comprimento restante: decode(encode(n)) == n em todo o intervalo do protocolo, e
//      valor acima do teto e recusado em vez de codificado errado;
//   3. PUBLISH e CONNECT codificados sao autoconsistentes: cada prefixo de tamanho bate
//      com o que vem depois, ou o codificador recusa com `std::length_error`.

#include "dauercollect/uplink/mqtt_codec.hpp"
#include "support/fuzz_input.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;
using dauercollect::fuzzing::require_value;
namespace mqtt = dauercollect::uplink;

namespace {

constexpr std::size_t max_remaining_length = 268'435'455; // 0xFF,0xFF,0xFF,0x7F
constexpr std::size_t max_string_length = 0xFFFF;
/// Teto dos textos gerados: passa um pouco do limite de 16 bits para exercitar a recusa.
constexpr std::size_t generated_string_ceiling = max_string_length + 4096;

/// Leitor sequencial de um pacote ja codificado, para conferir campo a campo.
class PacketWalker final {
public:
  explicit PacketWalker(std::span<const std::uint8_t> packet) noexcept : packet_{packet} {}

  [[nodiscard]] auto byte() -> std::uint8_t {
    require(position_ < packet_.size(), "pacote terminou antes do campo esperado");
    return packet_[position_++];
  }

  [[nodiscard]] auto u16() -> std::uint16_t {
    const auto high = byte();
    return static_cast<std::uint16_t>((high << 8U) | byte());
  }

  [[nodiscard]] auto string() -> std::string {
    const auto length = u16();
    require(packet_.size() - position_ >= length, "prefixo de tamanho maior que o pacote");
    auto text = FuzzInput::as_string(packet_.subspan(position_, length));
    position_ += length;
    return text;
  }

  /// Cabecalho fixo; devolve o tipo e confere que o comprimento restante e o real.
  auto header(std::uint8_t expected_first_byte) -> void {
    require(byte() == expected_first_byte, "primeiro byte do cabecalho fixo");
    const auto decoded = mqtt::decode_remaining_length(packet_.subspan(position_));
    const auto& remaining =
        require_value(decoded, "comprimento restante precisa ser decodificavel");
    position_ += remaining.byte_count;
    require(remaining.value == packet_.size() - position_,
            "comprimento restante precisa ser exatamente o tamanho do corpo");
  }

  [[nodiscard]] auto rest() const -> std::string {
    return FuzzInput::as_string(packet_.subspan(position_));
  }

  [[nodiscard]] auto at_end() const noexcept -> bool { return position_ == packet_.size(); }

private:
  std::span<const std::uint8_t> packet_;
  std::size_t position_{0};
};

/// Texto de tamanho escolhido pela entrada, de 0 ate um pouco alem do limite do protocolo.
[[nodiscard]] auto take_sized_string(FuzzInput& input) -> std::string {
  const auto length = input.take_integral<std::uint32_t>() % (generated_string_ceiling + 1);
  const auto fill = static_cast<char>(input.take_integral<std::uint8_t>());
  // Sem chaves: `std::string{length, fill}` escolheria o construtor de initializer_list e
  // daria uma string de dois caracteres.
  std::string text(length, fill);
  return text;
}

auto check_decoders(std::span<const std::uint8_t> bytes) -> void {
  if (const auto code = mqtt::decode_connack(bytes); code.has_value()) {
    require(bytes.size() == 4 && (bytes[0] >> 4U) == 2U && bytes[1] == 2U,
            "CONNACK aceito tem a forma exata");
  }

  if (const auto identifier = mqtt::decode_puback(bytes); identifier.has_value()) {
    require(bytes.size() == 4 && (bytes[0] >> 4U) == 4U && bytes[1] == 2U,
            "PUBACK aceito tem a forma exata");
  }

  if (mqtt::is_pingresp(bytes)) {
    require(bytes.size() == 2 && (bytes[0] >> 4U) == 13U && bytes[1] == 0U,
            "PINGRESP aceito tem a forma exata");
  }

  if (const auto length = mqtt::decode_remaining_length(bytes); length.has_value()) {
    require(length->byte_count >= 1 && length->byte_count <= 4, "varint tem de 1 a 4 bytes");
    require(length->value <= max_remaining_length, "varint decodificado nao passa do teto");
  }
}

auto check_remaining_length(std::size_t value) -> void {
  if (value > max_remaining_length) {
    bool refused = false;

    try {
      static_cast<void>(mqtt::encode_remaining_length(value));
    } catch (const std::length_error&) {
      refused = true;
    }

    require(refused, "comprimento acima do teto do protocolo precisa ser recusado");
    return;
  }

  const auto encoded = mqtt::encode_remaining_length(value);
  const auto decoded = mqtt::decode_remaining_length(encoded);
  require(decoded.has_value() && decoded->value == value && decoded->byte_count == encoded.size(),
          "decode(encode(n)) == n no intervalo do protocolo");
}

auto check_publish(const std::string& topic, const std::string& payload, std::uint16_t identifier)
    -> void {
  std::optional<mqtt::PacketBytes> packet;

  try {
    packet = mqtt::encode_publish(topic, payload, identifier);
  } catch (const std::length_error&) {
    require(topic.size() > max_string_length,
            "PUBLISH so pode ser recusado por topico longo demais");
    return;
  }

  require(topic.size() <= max_string_length, "topico acima de 65535 bytes nao pode ser codificado");

  PacketWalker walker{*packet};
  walker.header(0x32U); // PUBLISH, QoS 1, sem DUP, sem RETAIN
  require(walker.string() == topic, "topico codificado e o topico pedido");
  require(walker.u16() == identifier, "identificador do pacote preservado");
  require(walker.rest() == payload, "payload preservado byte a byte");
}

auto check_connect(const mqtt::ConnectOptions& options) -> void {
  std::optional<mqtt::PacketBytes> packet;
  const bool too_long = options.client_id.size() > max_string_length ||
                        options.username.size() > max_string_length ||
                        options.password.size() > max_string_length;

  try {
    packet = mqtt::encode_connect(options);
  } catch (const std::length_error&) {
    require(too_long, "CONNECT so pode ser recusado por campo longo demais");
    return;
  }

  // Senha longa demais sem usuario nao chega ao pacote (o codificador a omite), entao nao
  // ha o que recusar nesse caso.
  const bool password_sent = !options.username.empty() && !options.password.empty();
  require(options.client_id.size() <= max_string_length &&
              options.username.size() <= max_string_length &&
              (!password_sent || options.password.size() <= max_string_length),
          "campo acima de 65535 bytes nao pode ser codificado");

  PacketWalker walker{*packet};
  walker.header(0x10U);
  require(walker.string() == "MQTT", "nome do protocolo");
  require(walker.byte() == 4U, "nivel 4 == MQTT 3.1.1");

  const auto flags = walker.byte();
  require((flags & 0x01U) == 0U, "bit reservado das flags precisa ser zero");
  require(((flags & 0x02U) != 0U) == options.clean_session, "clean session preservado");
  require(walker.u16() == options.keep_alive_seconds, "keep-alive preservado");
  require(walker.string() == options.client_id, "client id preservado");

  if ((flags & 0x80U) != 0U) {
    require(walker.string() == options.username, "usuario preservado");
  }

  if ((flags & 0x40U) != 0U) {
    require((flags & 0x80U) != 0U, "senha so vai junto com usuario");
    require(walker.string() == options.password, "senha preservada");
  }

  require(walker.at_end(), "nada sobra depois do ultimo campo do CONNECT");
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): nome fixado pela interface do libFuzzer.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  const std::span bytes{data, size};
  check_decoders(bytes);

  FuzzInput input{bytes};
  // Metade das vezes perto do teto, para o fuzzer nao precisar adivinhar o limite.
  const auto raw_length = input.take_integral<std::uint32_t>();
  const auto length = input.take_bool() ? max_remaining_length - 2 + (raw_length % 5) : raw_length;
  check_remaining_length(length);

  const auto topic = take_sized_string(input);
  const auto identifier = input.take_integral<std::uint16_t>();
  check_publish(topic, input.take_short_string(255), identifier);

  mqtt::ConnectOptions options;
  options.keep_alive_seconds = input.take_integral<std::uint16_t>();
  options.clean_session = input.take_bool();
  options.client_id = take_sized_string(input);
  options.username = input.take_bool() ? take_sized_string(input) : std::string{};
  options.password = input.take_bool() ? take_sized_string(input) : std::string{};
  check_connect(options);

  return 0;
}
