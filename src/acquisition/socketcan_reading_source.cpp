#include "dauercollect/acquisition/socketcan_reading_source.hpp"

#include "dauercollect/acquisition/j1939.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/sequence_generator.hpp"
#include "dauercollect/platform/posix_error.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <format>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

namespace dauercollect::acquisition {
namespace {

[[nodiscard]] auto describe_errno(std::string_view action, std::string_view interface_name)
    -> std::string {
  return std::format("{} falhou para a interface '{}': {}", action, interface_name,
                     std::strerror(errno));
}

/// Converte o quadro do kernel no tipo do dominio de decodificacao.
///
/// Descarta quadro que nao seja estendido: J1939 usa exclusivamente identificador de 29
/// bits, e um quadro padrao no mesmo barramento pertence a outro protocolo.
[[nodiscard]] auto to_can_frame(const ::can_frame& raw) noexcept -> std::optional<CanFrame> {
  if ((raw.can_id & CAN_EFF_FLAG) == 0U || (raw.can_id & CAN_ERR_FLAG) != 0U ||
      (raw.can_id & CAN_RTR_FLAG) != 0U) {
    return std::nullopt;
  }

  CanFrame frame;
  frame.identifier = raw.can_id & CAN_EFF_MASK;
  // O kernel expoe o comprimento por uniao anonima (`len` e o antigo `can_dlc` ocupam o
  // mesmo byte); nao ha acessor alternativo na interface de C.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-union-access)
  frame.length = std::min<std::size_t>(raw.can_dlc, frame.data.size());
  std::copy_n(std::begin(raw.data), frame.length, frame.data.begin());

  return frame;
}

} // namespace

SocketCanReadingSource::SocketCanReadingSource(Options options)
    : options_{std::move(options)},
      descriptor_{::socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW)} {
  if (descriptor_ < 0) {
    throw std::runtime_error{describe_errno("socket(PF_CAN)", options_.interface_name)};
  }

  // `request` nasce zerado e a copia para em `sizeof - 1`, entao o terminador ja esta no
  // lugar: escreve-lo de novo seria um acesso indexado sem nada a acrescentar.
  ::ifreq request{};
  static_cast<void>(options_.interface_name.copy(request.ifr_name, sizeof(request.ifr_name) - 1));

  if (::ioctl(descriptor_, SIOCGIFINDEX, &request) < 0) {
    const auto message = describe_errno("ioctl(SIOCGIFINDEX)", options_.interface_name);
    ::close(descriptor_);
    descriptor_ = -1;
    throw std::runtime_error{message};
  }

  ::sockaddr_can address{};
  address.can_family = AF_CAN;
  address.can_ifindex = request.ifr_ifindex;

  // O cast e a forma que a API de socket impoe: `bind` recebe `sockaddr` generico e cada
  // familia passa a sua struct especifica por cima. Nao ha alternativa em C++ puro.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
  const auto* const generic_address = reinterpret_cast<const ::sockaddr*>(&address);

  if (::bind(descriptor_, generic_address, sizeof(address)) < 0) {
    const auto message = describe_errno("bind", options_.interface_name);
    ::close(descriptor_);
    descriptor_ = -1;
    throw std::runtime_error{message};
  }
}

SocketCanReadingSource::~SocketCanReadingSource() {
  if (descriptor_ >= 0) {
    ::close(descriptor_);
  }
}

auto SocketCanReadingSource::next_reading() -> std::optional<domain::Reading> {
  if (ready_.empty()) {
    fill_buffer();
  }

  if (ready_.empty()) {
    return std::nullopt;
  }

  const auto signal = ready_.front();
  ready_.pop_front();

  // O instante e o da aquisicao, marcado aqui, no ponto mais proximo da chegada do
  // quadro que este desenho alcanca. Marca-lo na publicacao registraria quando a rede
  // voltou, nao quando a maquina mediu -- e depois de uma hora de fila offline, os dois
  // nao tem nada a ver um com o outro.
  return domain::Reading{
      options_.equipment,
      signal.spn,
      signal.raw_value,
      std::chrono::system_clock::now(),
      sequences_.next(options_.equipment),
  };
}

auto SocketCanReadingSource::sequences() noexcept -> domain::SequenceGenerator& {
  return sequences_;
}

auto SocketCanReadingSource::ignored_frames() const noexcept -> std::size_t {
  return ignored_frames_;
}

auto SocketCanReadingSource::fill_buffer() -> void {
  // O teto conta quadros efetivamente lidos, e nao voltas do laco: uma sequencia de
  // `EINTR` nao pode consumir o orcamento do ciclo e devolver o controle sem ter lido
  // nada, deixando o barramento acumular no buffer do kernel.
  std::size_t frames_read = 0;

  while (frames_read < options_.frames_per_batch) {
    ::can_frame raw{};
    const auto result = ::read(descriptor_, &raw, sizeof(raw));

    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }

      // Socket nao bloqueante sem dado devolve EAGAIN, que aqui significa "barramento
      // quieto agora", nao falha. Qualquer outro erro e real e sobe.
      if (platform::is_would_block(errno)) {
        return;
      }

      throw std::runtime_error{describe_errno("read", options_.interface_name)};
    }

    ++frames_read;

    if (static_cast<std::size_t>(result) < sizeof(raw)) {
      continue;
    }

    const auto frame = to_can_frame(raw);

    if (!frame.has_value()) {
      ++ignored_frames_;
      continue;
    }

    const auto signals = decode_frame(*frame);

    if (signals.empty()) {
      ++ignored_frames_;
      continue;
    }

    ready_.insert(ready_.end(), signals.begin(), signals.end());
  }
}

} // namespace dauercollect::acquisition
