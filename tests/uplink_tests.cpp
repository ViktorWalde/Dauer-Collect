#include "dauercollect/uplink/mqtt_codec.hpp"
#include "support/test_harness.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

using dauercollect::testing::TestRunner;
using dauercollect::uplink::PacketBytes;

namespace {

/// Um comprimento e a sequencia de bytes que a especificacao manda produzir para ele.
struct VarintCase final {
  std::size_t length{0};
  PacketBytes expected;
};

/// Reproduz os bytes de um pacote como texto legivel, para a mensagem de falha dizer o
/// que veio em vez de so dizer que nao bateu.
[[nodiscard]] auto describe(const PacketBytes& packet) -> std::string {
  std::string text;

  for (const auto byte : packet) {
    text += std::format("{:02x} ", byte);
  }

  return text;
}

auto remaining_length_covers_every_varint_boundary(TestRunner& runner) -> void {
  using dauercollect::uplink::encode_remaining_length;

  // As fronteiras sao onde este campo quebra na pratica: 127 cabe em um byte, 128 exige
  // dois. Um cliente testado so com payload pequeno passa aqui e falha na primeira
  // mensagem de mais de 127 bytes, ja em campo.
  const std::array<VarintCase, 9> cases{{
      {.length = 0, .expected = {0x00}},
      {.length = 1, .expected = {0x01}},
      {.length = 127, .expected = {0x7F}},
      {.length = 128, .expected = {0x80, 0x01}},
      {.length = 16383, .expected = {0xFF, 0x7F}},
      {.length = 16384, .expected = {0x80, 0x80, 0x01}},
      {.length = 2097151, .expected = {0xFF, 0xFF, 0x7F}},
      {.length = 2097152, .expected = {0x80, 0x80, 0x80, 0x01}},
      {.length = 268435455, .expected = {0xFF, 0xFF, 0xFF, 0x7F}},
  }};

  for (const auto& item : cases) {
    const auto encoded = encode_remaining_length(item.length);
    runner.expect(encoded == item.expected,
                  "comprimento restante deve seguir a codificacao da especificacao: " +
                      describe(encoded));
  }
}

auto remaining_length_round_trips(TestRunner& runner) -> void {
  using dauercollect::uplink::decode_remaining_length;
  using dauercollect::uplink::encode_remaining_length;

  for (const std::size_t length : {std::size_t{0}, std::size_t{1}, std::size_t{127},
                                   std::size_t{128}, std::size_t{16384}, std::size_t{268435455}}) {
    const auto encoded = encode_remaining_length(length);
    const auto decoded = decode_remaining_length(encoded);

    runner.expect(decoded.has_value() && decoded->value == length &&
                      decoded->byte_count == encoded.size(),
                  "comprimento restante deve voltar identico da decodificacao");
  }
}

auto remaining_length_rejects_a_malformed_varint(TestRunner& runner) -> void {
  using dauercollect::uplink::decode_remaining_length;

  // Bit de continuacao ligado em todos os quatro bytes: a especificacao trata isso como
  // pacote malformado, nao como numero maior. Aceitar deixaria um broker hostil (ou um
  // socket dessincronizado) pedir uma alocacao arbitraria.
  const PacketBytes overlong{0x80, 0x80, 0x80, 0x80};
  runner.expect(!decode_remaining_length(overlong).has_value(),
                "varint de mais de quatro bytes deve ser recusado");

  const PacketBytes truncated{0x80};
  runner.expect(!decode_remaining_length(truncated).has_value(),
                "varint incompleto deve ser recusado, e nao lido como zero");
}

auto connect_packet_matches_the_specification(TestRunner& runner) -> void {
  using dauercollect::uplink::ConnectOptions;
  using dauercollect::uplink::encode_connect;

  ConnectOptions options;
  options.client_id = "dc";
  options.keep_alive_seconds = 60;

  const PacketBytes expected{
      0x10,                           // CONNECT, sem flags
      0x0E,                           // comprimento restante: 14
      0x00, 0x04, 'M', 'Q', 'T', 'T', // nome do protocolo
      0x04,                           // nivel 4 == MQTT 3.1.1
      0x02,                           // flags: clean session
      0x00, 0x3C,                     // keep alive: 60 s
      0x00, 0x02, 'd', 'c',           // identificador do cliente
  };

  const auto encoded = encode_connect(options);
  runner.expect(encoded == expected,
                "CONNECT deve bater byte a byte com a especificacao: " + describe(encoded));
}

auto connect_sends_the_password_only_with_a_username(TestRunner& runner) -> void {
  using dauercollect::uplink::ConnectOptions;
  using dauercollect::uplink::encode_connect;

  ConnectOptions options;
  options.client_id = "dc";
  options.password = "segredo";

  // Senha sem usuario e pacote malformado pela secao 3.1.2.9, e o broker responde
  // fechando a conexao sem dizer por que. O codec nao pode produzir esse pacote.
  const auto encoded = encode_connect(options);

  runner.expect((encoded[9] & 0x40U) == 0U, "flag de senha nao pode aparecer sem usuario");
  runner.expect((encoded[9] & 0x80U) == 0U, "flag de usuario nao pode aparecer sem usuario");
}

auto publish_uses_qos_one_and_carries_the_identifier(TestRunner& runner) -> void {
  using dauercollect::uplink::encode_publish;

  const auto encoded = encode_publish("dauer/f/e", "{}", 0x1234U);

  runner.expect((encoded[0] >> 4U) == 3U, "o tipo do pacote deve ser PUBLISH");
  runner.expect((encoded[0] & 0x06U) == 0x02U, "QoS deve ser 1");
  runner.expect((encoded[0] & 0x01U) == 0U,
                "RETAIN deve ficar desligado: telemetria retida vira dado velho servido como novo");
  runner.expect((encoded[0] & 0x08U) == 0U, "DUP deve ficar desligado na primeira tentativa");

  // Topico ocupa 2 + 9 bytes; o identificador vem logo depois, em big-endian.
  runner.expect(encoded[2 + 2 + 9] == 0x12U && encoded[2 + 2 + 9 + 1] == 0x34U,
                "o identificador do pacote deve seguir o topico, em big-endian");
}

// D-07. O prefixo de tamanho dos campos de texto tem 16 bits (secao 1.5.3) e o comprimento
// restante cabe em quatro bytes de varint (secao 2.2.3). Antes da correcao, passar disso nao
// dava erro: um topico de 65 536 bytes saia declarado com tamanho 0, e o broker lia o proprio
// topico como o resto do pacote; acima do teto, o varint saia ilegivel.
auto codec_refuses_lengths_the_protocol_cannot_declare(TestRunner& runner) -> void {
  using dauercollect::uplink::ConnectOptions;
  using dauercollect::uplink::decode_remaining_length;
  using dauercollect::uplink::encode_connect;
  using dauercollect::uplink::encode_publish;
  using dauercollect::uplink::encode_remaining_length;

  constexpr std::size_t max_string_length = 0xFFFF;
  constexpr std::size_t max_remaining_length = 268'435'455;
  const std::string longest(max_string_length, 't');
  const std::string too_long(max_string_length + 1, 't');

  // O maior topico declaravel passa, com o tamanho certo no prefixo.
  const auto accepted = encode_publish(longest, "{}", 1U);
  const auto header = decode_remaining_length(std::span{accepted}.subspan(1));
  const auto prefix = 1 + (header.has_value() ? header->byte_count : 0);

  runner.expect(header.has_value() && accepted[prefix] == 0xFFU && accepted[prefix + 1] == 0xFFU,
                "topico de 65 535 bytes deve sair com esse tamanho no prefixo");

  runner.expect_throws<std::length_error>(
      [&] { static_cast<void>(encode_publish(too_long, "{}", 1U)); },
      "topico de 65 536 bytes deve ser recusado, nao declarado com tamanho 0");

  ConnectOptions long_client;
  long_client.client_id = too_long;
  runner.expect_throws<std::length_error>(
      [&] { static_cast<void>(encode_connect(long_client)); },
      "identificador de cliente longo demais deve ser recusado");

  ConnectOptions long_username;
  long_username.client_id = "dc";
  long_username.username = too_long;
  runner.expect_throws<std::length_error>([&] { static_cast<void>(encode_connect(long_username)); },
                                          "usuario longo demais deve ser recusado");

  ConnectOptions long_password;
  long_password.client_id = "dc";
  long_password.username = "u";
  long_password.password = too_long;
  runner.expect_throws<std::length_error>([&] { static_cast<void>(encode_connect(long_password)); },
                                          "senha longa demais deve ser recusada");

  runner.expect(encode_remaining_length(max_remaining_length) ==
                    PacketBytes{0xFFU, 0xFFU, 0xFFU, 0x7FU},
                "o maior comprimento restante cabe em quatro bytes");
  runner.expect_throws<std::length_error>(
      [&] { static_cast<void>(encode_remaining_length(max_remaining_length + 1)); },
      "comprimento acima do teto deve ser recusado, nao codificado ilegivel");
}

auto connack_and_puback_are_read_strictly(TestRunner& runner) -> void {
  using dauercollect::uplink::ConnectReturnCode;
  using dauercollect::uplink::decode_connack;
  using dauercollect::uplink::decode_puback;

  const PacketBytes accepted{0x20, 0x02, 0x00, 0x00};
  runner.expect(decode_connack(accepted) == ConnectReturnCode::Accepted,
                "CONNACK aceito deve ser reconhecido");

  const PacketBytes refused{0x20, 0x02, 0x00, 0x05};
  runner.expect(decode_connack(refused) == ConnectReturnCode::NotAuthorized,
                "CONNACK recusado deve preservar o motivo");

  const PacketBytes unknown_code{0x20, 0x02, 0x00, 0x42};
  runner.expect(!decode_connack(unknown_code).has_value(),
                "codigo de retorno fora da faixa nao pode virar um valor de enum invalido");

  const PacketBytes wrong_type{0x40, 0x02, 0x00, 0x00};
  runner.expect(!decode_connack(wrong_type).has_value(),
                "pacote de outro tipo nao pode ser lido como CONNACK");

  const PacketBytes puback{0x40, 0x02, 0x12, 0x34};
  runner.expect(decode_puback(puback) == 0x1234U,
                "PUBACK deve devolver o identificador confirmado");

  const PacketBytes short_puback{0x40, 0x02, 0x12};
  runner.expect(!decode_puback(short_puback).has_value(),
                "PUBACK incompleto nao pode confirmar coisa nenhuma");
}

auto pingresp_is_recognised_strictly(TestRunner& runner) -> void {
  using dauercollect::uplink::is_pingresp;

  const PacketBytes pingresp{0xD0, 0x00};
  runner.expect(is_pingresp(pingresp), "PINGRESP de dois bytes deve ser reconhecido");

  // Um PUBACK aceito como PINGRESP seria pior do que um ping perdido: a sessao pareceria
  // viva e o PUBACK teria sido consumido fora do lugar, deixando a proxima publicacao a
  // espera de uma confirmacao que ja passou.
  const PacketBytes puback{0x40, 0x02, 0x00, 0x01};
  runner.expect(!is_pingresp(puback), "pacote de outro tipo nao pode passar por PINGRESP");

  const PacketBytes truncated{0xD0};
  runner.expect(!is_pingresp(truncated), "PINGRESP incompleto nao confirma sessao viva");

  const PacketBytes wrong_length{0xD0, 0x01, 0x00};
  runner.expect(!is_pingresp(wrong_length),
                "PINGRESP com corpo nao segue a especificacao e deve ser recusado");
}

auto pingreq_and_disconnect_have_no_body(TestRunner& runner) -> void {
  using dauercollect::uplink::encode_disconnect;
  using dauercollect::uplink::encode_pingreq;

  const PacketBytes expected_ping{0xC0, 0x00};
  const PacketBytes expected_disconnect{0xE0, 0x00};

  // O byte de comprimento zero e obrigatorio: omiti-lo faria o broker ler o inicio do
  // proximo pacote como se fosse o comprimento deste.
  runner.expect(encode_pingreq() == expected_ping, "PINGREQ deve ter dois bytes exatos");
  runner.expect(encode_disconnect() == expected_disconnect,
                "DISCONNECT deve ter dois bytes exatos");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("comprimento restante cobre as fronteiras do varint",
             remaining_length_covers_every_varint_boundary);
  runner.run("comprimento restante faz ida e volta", remaining_length_round_trips);
  runner.run("comprimento restante recusa varint malformado",
             remaining_length_rejects_a_malformed_varint);
  runner.run("CONNECT bate com a especificacao", connect_packet_matches_the_specification);
  runner.run("CONNECT nao manda senha sem usuario",
             connect_sends_the_password_only_with_a_username);
  runner.run("PUBLISH usa QoS 1 e carrega identificador",
             publish_uses_qos_one_and_carries_the_identifier);
  runner.run("codec recusa tamanho que o protocolo nao declara (D-07)",
             codec_refuses_lengths_the_protocol_cannot_declare);
  runner.run("CONNACK e PUBACK sao lidos com rigor", connack_and_puback_are_read_strictly);
  runner.run("PINGREQ e DISCONNECT nao tem corpo", pingreq_and_disconnect_have_no_body);
  runner.run("PINGRESP e reconhecido com rigor", pingresp_is_recognised_strictly);

  return runner.report();
}
