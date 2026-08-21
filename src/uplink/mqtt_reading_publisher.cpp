#include "dauercollect/uplink/mqtt_reading_publisher.hpp"

#include "dauercollect/domain/reading.hpp"
#include "dauercollect/platform/posix_error.hpp"
#include "dauercollect/serialization/reading_json.hpp"
#include "dauercollect/uplink/mqtt_codec.hpp"

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <format>
#include <netdb.h>
#include <optional>
#include <poll.h>
#include <span>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

namespace dauercollect::uplink {
namespace {

using Clock = std::chrono::steady_clock;

/// Espera o socket sinalizar alguma coisa e devolve o que ele sinalizou.
///
/// `poll` em vez de `SO_RCVTIMEO`: o prazo aqui e da operacao inteira (enviar, esperar o
/// PUBACK), nao de cada chamada de socket. Com timeout por chamada, um broker que
/// mandasse um byte por vez renovaria o prazo indefinidamente e a operacao nunca
/// terminaria.
///
/// Devolve os `revents` crus, inclusive `POLLERR`, em vez de julgar sozinho se deu certo:
/// quem espera dado trata `POLLERR` como fim de linha, mas quem espera o resultado de um
/// `connect` precisa exatamente desse aviso para ir buscar o motivo em `SO_ERROR`.
[[nodiscard]] auto poll_until(int descriptor, short events, Clock::time_point deadline)
    -> std::optional<short> {
  while (true) {
    const auto remaining =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now());

    if (remaining.count() <= 0) {
      return std::nullopt;
    }

    ::pollfd entry{};
    entry.fd = descriptor;
    entry.events = events;

    const int ready = ::poll(&entry, 1, static_cast<int>(remaining.count()));

    if (ready > 0) {
      return entry.revents;
    }

    if (ready == 0 || errno != EINTR) {
      return std::nullopt;
    }
  }
}

/// Espera o socket ficar utilizavel para transferir dados.
[[nodiscard]] auto wait_ready(int descriptor, short events, Clock::time_point deadline) -> bool {
  const auto revents = poll_until(descriptor, events, deadline);

  return revents.has_value() && (*revents & (POLLERR | POLLHUP | POLLNVAL)) == 0;
}

[[nodiscard]] auto send_all(int descriptor, std::span<const std::uint8_t> data,
                            Clock::time_point deadline) -> bool {
  std::size_t sent = 0;

  while (sent < data.size()) {
    // MSG_NOSIGNAL: sem ele, escrever em conexao que o broker fechou mata o processo com
    // SIGPIPE. O coletor precisa tratar isso como falha de publicacao, nao como morte.
    const auto remaining = data.subspan(sent);
    const auto result = ::send(descriptor, remaining.data(), remaining.size(), MSG_NOSIGNAL);

    if (result > 0) {
      sent += static_cast<std::size_t>(result);
      continue;
    }

    if (result < 0 && errno == EINTR) {
      continue;
    }

    if (result < 0 && platform::is_would_block(errno)) {
      if (!wait_ready(descriptor, POLLOUT, deadline)) {
        return false;
      }

      continue;
    }

    return false;
  }

  return true;
}

[[nodiscard]] auto receive_exactly(int descriptor, std::size_t count, Clock::time_point deadline)
    -> std::optional<PacketBytes> {
  PacketBytes buffer(count);
  std::size_t received = 0;

  while (received < count) {
    if (!wait_ready(descriptor, POLLIN, deadline)) {
      return std::nullopt;
    }

    const std::span<std::uint8_t> remaining = std::span{buffer}.subspan(received);
    const auto result = ::recv(descriptor, remaining.data(), remaining.size(), 0);

    if (result > 0) {
      received += static_cast<std::size_t>(result);
      continue;
    }

    if (result < 0 && (errno == EINTR || platform::is_would_block(errno))) {
      continue;
    }

    // Zero significa fim de conexao: o broker fechou. Tratar como sucesso parcial deixaria
    // o chamador esperando um pacote que nunca vem.
    return std::nullopt;
  }

  return buffer;
}

/// Le um pacote MQTT inteiro: cabecalho fixo, varint de comprimento, corpo.
[[nodiscard]] auto receive_packet(int descriptor, Clock::time_point deadline)
    -> std::optional<PacketBytes> {
  auto packet = receive_exactly(descriptor, 1, deadline);

  if (!packet.has_value()) {
    return std::nullopt;
  }

  // O varint tem tamanho variavel, entao ele e lido byte a byte ate o bit de continuacao
  // cair. Ler um bloco fixo consumiria bytes do proximo pacote.
  PacketBytes length_bytes;

  while (length_bytes.size() < 4) {
    auto next = receive_exactly(descriptor, 1, deadline);

    if (!next.has_value()) {
      return std::nullopt;
    }

    length_bytes.push_back(next->front());

    if ((next->front() & 0x80U) == 0U) {
      break;
    }
  }

  const auto remaining = decode_remaining_length(length_bytes);

  if (!remaining.has_value()) {
    return std::nullopt;
  }

  packet->insert(packet->end(), length_bytes.begin(), length_bytes.end());

  if (remaining->value > 0) {
    auto body = receive_exactly(descriptor, remaining->value, deadline);

    if (!body.has_value()) {
      return std::nullopt;
    }

    packet->insert(packet->end(), body->begin(), body->end());
  }

  return packet;
}

[[nodiscard]] auto describe_return_code(ConnectReturnCode code) -> std::string_view {
  switch (code) {
  case ConnectReturnCode::Accepted:
    return "aceito";
  case ConnectReturnCode::UnacceptableProtocolVersion:
    return "versao de protocolo recusada";
  case ConnectReturnCode::IdentifierRejected:
    return "identificador de cliente recusado";
  case ConnectReturnCode::ServerUnavailable:
    return "broker indisponivel";
  case ConnectReturnCode::BadCredentials:
    return "usuario ou senha invalidos";
  case ConnectReturnCode::NotAuthorized:
    return "nao autorizado";
  }

  return "codigo desconhecido";
}

} // namespace

MqttReadingPublisher::MqttReadingPublisher(Options options) : options_{std::move(options)} {}

MqttReadingPublisher::~MqttReadingPublisher() {
  disconnect();
}

auto MqttReadingPublisher::is_connected() const noexcept -> bool {
  return descriptor_ >= 0;
}

auto MqttReadingPublisher::last_error() const -> const std::string& {
  return last_error_;
}

auto MqttReadingPublisher::fail(std::string reason) -> void {
  last_error_ = std::move(reason);

  if (descriptor_ >= 0) {
    ::close(descriptor_);
    descriptor_ = -1;
  }
}

auto MqttReadingPublisher::disconnect() noexcept -> void {
  if (descriptor_ < 0) {
    return;
  }

  // Melhor esforco: se o DISCONNECT nao sair, o broker descobre pelo keep-alive. Nao ha
  // o que tratar, e este metodo e chamado do destrutor, onde excecao seria fatal.
  const auto packet = encode_disconnect();
  static_cast<void>(send_all(descriptor_, packet, Clock::now() + options_.operation_timeout));

  ::close(descriptor_);
  descriptor_ = -1;
}

auto MqttReadingPublisher::next_packet_identifier() noexcept -> std::uint16_t {
  // Zero e reservado pela especificacao para "sem identificador"; a numeracao volta para
  // 1 depois de 65535 em vez de passar por ele.
  packet_identifier_ =
      packet_identifier_ == 0xFFFFU ? 1U : static_cast<std::uint16_t>(packet_identifier_ + 1U);

  return packet_identifier_;
}

auto MqttReadingPublisher::open_connection() -> bool {
  const auto deadline = Clock::now() + options_.connect_timeout;
  const auto port = std::to_string(options_.port);

  ::addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;

  ::addrinfo* results = nullptr;
  const int lookup = ::getaddrinfo(options_.host.c_str(), port.c_str(), &hints, &results);

  if (lookup != 0) {
    fail(std::format("resolucao de '{}' falhou: {}", options_.host, ::gai_strerror(lookup)));
    return false;
  }

  int connected = -1;

  // Percorre todos os enderecos devolvidos, e nao so o primeiro: um host com IPv6 e IPv4
  // pode ter o registro IPv6 sem rota, e parar no primeiro deixaria o coletor offline em
  // uma rede perfeitamente funcional.
  for (const ::addrinfo* candidate = results; candidate != nullptr;
       candidate = candidate->ai_next) {
    // Socket nao bloqueante desde a criacao. Um `connect` bloqueante em host sem rota so
    // desiste depois do timeout do TCP, da ordem de dois minutos: o coletor pararia de
    // coletar durante esse tempo, e o prazo configurado aqui nao valeria nada.
    const int descriptor =
        ::socket(candidate->ai_family, candidate->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK,
                 candidate->ai_protocol);

    if (descriptor < 0) {
      continue;
    }

    if (::connect(descriptor, candidate->ai_addr, candidate->ai_addrlen) == 0) {
      connected = descriptor;
      break;
    }

    // EINPROGRESS nao e erro: o handshake continua em segundo plano e o socket sinaliza
    // quando termina. O resultado real esta em SO_ERROR, e nao no `revents` -- um socket
    // que "sinalizou" pode ter falhado com conexao recusada.
    if (errno == EINPROGRESS) {
      int socket_error = ETIMEDOUT;

      if (poll_until(descriptor, POLLOUT, deadline).has_value()) {
        ::socklen_t error_size = sizeof(socket_error);

        if (::getsockopt(descriptor, SOL_SOCKET, SO_ERROR, &socket_error, &error_size) != 0) {
          socket_error = errno;
        }
      }

      if (socket_error == 0) {
        connected = descriptor;
        break;
      }

      // Sem isto, `errno` continuaria com o EINPROGRESS da chamada anterior e o log diria
      // "operacao em andamento" para uma conexao que foi recusada -- a mensagem mandaria
      // quem estivesse diagnosticando procurar rede lenta em vez de broker parado.
      errno = socket_error;
    }

    ::close(descriptor);
  }

  ::freeaddrinfo(results);

  if (connected < 0) {
    fail(std::format("conexao com {}:{} falhou: {}", options_.host, options_.port,
                     std::strerror(errno)));
    return false;
  }

  descriptor_ = connected;

  ConnectOptions connect_options;
  connect_options.client_id = options_.client_id;
  connect_options.keep_alive_seconds = options_.keep_alive_seconds;
  connect_options.username = options_.username;
  connect_options.password = options_.password;

  const auto connect_packet = encode_connect(connect_options);

  if (!send_all(descriptor_, connect_packet, deadline)) {
    fail(std::format("envio do CONNECT para {}:{} falhou", options_.host, options_.port));
    return false;
  }

  const auto response = receive_packet(descriptor_, deadline);

  if (!response.has_value()) {
    fail(std::format("CONNACK de {}:{} nao chegou no prazo", options_.host, options_.port));
    return false;
  }

  const auto return_code = decode_connack(*response);

  if (!return_code.has_value()) {
    fail("resposta ao CONNECT nao e um CONNACK valido");
    return false;
  }

  if (*return_code != ConnectReturnCode::Accepted) {
    fail(std::format("broker recusou a conexao: {}", describe_return_code(*return_code)));
    return false;
  }

  last_activity_ = Clock::now();
  last_error_.clear();
  return true;
}

auto MqttReadingPublisher::ensure_connected() -> bool {
  return is_connected() || open_connection();
}

auto MqttReadingPublisher::publish(const domain::Reading& reading) -> bool {
  try {
    if (!ensure_connected()) {
      return false;
    }

    const auto deadline = Clock::now() + options_.operation_timeout;
    const auto identifier = next_packet_identifier();
    const auto packet =
        encode_publish(reading.mqtt_topic(), serialization::to_mqtt_payload(reading), identifier);

    if (!send_all(descriptor_, packet, deadline)) {
      fail(std::format("envio do PUBLISH para {}:{} falhou", options_.host, options_.port));
      return false;
    }

    // Espera o PUBACK *deste* pacote. Aceitar qualquer PUBACK confirmaria uma leitura
    // pela entrega de outra, e a fila descartaria algo que o broker nunca recebeu.
    const auto response = receive_packet(descriptor_, deadline);

    if (!response.has_value()) {
      fail("PUBACK nao chegou no prazo");
      return false;
    }

    const auto acknowledged = decode_puback(*response);

    if (!acknowledged.has_value() || *acknowledged != identifier) {
      fail("PUBACK fora de ordem ou malformado");
      return false;
    }

    last_activity_ = Clock::now();
    last_error_.clear();
    return true;
  } catch (const std::exception& error) {
    // Rede ruim nao pode derrubar o coletor. Traduzir qualquer excecao inesperada em
    // "nao publicou" mantem a leitura na fila, que e o comportamento seguro.
    fail(std::format("erro inesperado ao publicar: {}", error.what()));
    return false;
  }
}

auto MqttReadingPublisher::keep_alive() -> bool {
  try {
    // Sem conexao nao ha sessao a manter, e abrir uma so para pingar gastaria rede para
    // sustentar um canal que nenhuma leitura esta esperando. Quem conecta e `publish`,
    // quando de fato existe algo a entregar.
    if (!is_connected() || options_.keep_alive_seconds == 0) {
      return true;
    }

    // Metade do prazo, e nao o prazo inteiro: o ping precisa *chegar* antes de o broker
    // desistir, e a folga cobre a viagem de rede e um ciclo atrasado do laco. A
    // especificacao da ao broker o direito de derrubar a partir de uma vez e meia o
    // keep-alive; mirar no limite seria apostar na latencia.
    const auto interval = std::chrono::seconds{options_.keep_alive_seconds} / 2;

    if (Clock::now() - last_activity_ < interval) {
      return true;
    }

    const auto deadline = Clock::now() + options_.operation_timeout;
    const auto packet = encode_pingreq();

    if (!send_all(descriptor_, packet, deadline)) {
      fail(std::format("envio do PINGREQ para {}:{} falhou", options_.host, options_.port));
      return false;
    }

    // A resposta e conferida, e nao apenas aguardada: um broker que devolvesse outro
    // pacote deixaria um byte orfao no fluxo, e o proximo PUBACK seria lido deslocado.
    const auto response = receive_packet(descriptor_, deadline);

    if (!response.has_value() || !is_pingresp(*response)) {
      fail("PINGRESP nao chegou no prazo ou veio malformado");
      return false;
    }

    last_activity_ = Clock::now();
    last_error_.clear();
    return true;
  } catch (const std::exception& error) {
    fail(std::format("erro inesperado ao manter a sessao: {}", error.what()));
    return false;
  }
}

} // namespace dauercollect::uplink
