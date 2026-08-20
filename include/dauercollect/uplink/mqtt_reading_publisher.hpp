#pragma once

#include "dauercollect/domain/reading.hpp"
#include "dauercollect/uplink/reading_publisher.hpp"

#include <chrono>
#include <cstdint>
#include <string>

namespace dauercollect::uplink {

/// Publicador MQTT 3.1.1 sobre TCP, escrito diretamente sobre o codec deste projeto.
///
/// A regra que organiza a classe inteira: **`publish` nunca lanca**. A porta promete
/// devolver `false` quando a entrega falha, e o coletor conta com isso para transformar
/// broker fora do ar em fila que cresce. Excecao vazando daqui derrubaria o processo
/// exatamente no cenario que o projeto existe para sobreviver -- rede ruim em campo.
///
/// A conexao e preguicosa e auto-recuperavel: `publish` conecta se preciso, e qualquer
/// erro de socket marca a conexao como morta para que a proxima tentativa reconecte, em
/// vez de insistir em um descritor invalido.
class MqttReadingPublisher final : public ReadingPublisher {
public:
  struct Options final {
    std::string host{"127.0.0.1"};
    std::uint16_t port{1883};

    /// Identificador de cliente. Deve ser estavel entre reinicios do mesmo coletor.
    std::string client_id{"dauercollect"};

    std::string username;
    std::string password;

    std::uint16_t keep_alive_seconds{60};

    /// Teto para estabelecer a conexao TCP e receber o CONNACK.
    std::chrono::milliseconds connect_timeout{std::chrono::seconds{5}};

    /// Teto para receber o PUBACK de uma publicacao.
    ///
    /// Existe porque broker sobrecarregado nao fecha a conexao: ele simplesmente para de
    /// responder. Sem prazo, o coletor ficaria parado em `read` para sempre e deixaria de
    /// coletar, trocando uma falha visivel por um processo vivo que nao faz nada.
    std::chrono::milliseconds operation_timeout{std::chrono::seconds{5}};
  };

  explicit MqttReadingPublisher(Options options);

  MqttReadingPublisher(const MqttReadingPublisher&) = delete;
  MqttReadingPublisher(MqttReadingPublisher&&) = delete;
  auto operator=(const MqttReadingPublisher&) -> MqttReadingPublisher& = delete;
  auto operator=(MqttReadingPublisher&&) -> MqttReadingPublisher& = delete;
  ~MqttReadingPublisher() override;

  /// Publica com QoS 1 e so devolve `true` depois do PUBACK correspondente.
  [[nodiscard]] auto publish(const domain::Reading& reading) -> bool override;

  [[nodiscard]] auto is_connected() const noexcept -> bool;

  /// Encerra a sessao educadamente (DISCONNECT) e fecha o socket.
  auto disconnect() noexcept -> void;

  /// Ultimo erro observado, para log. Vazio enquanto nada falhou.
  [[nodiscard]] auto last_error() const -> const std::string&;

private:
  [[nodiscard]] auto ensure_connected() -> bool;
  [[nodiscard]] auto open_connection() -> bool;
  [[nodiscard]] auto next_packet_identifier() noexcept -> std::uint16_t;
  auto fail(std::string reason) -> void;

  Options options_;
  int descriptor_{-1};
  std::uint16_t packet_identifier_{0};
  std::string last_error_;
};

} // namespace dauercollect::uplink
