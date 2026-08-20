#include "dauercollect/platform/signal_handling.hpp"

#include <csignal>

namespace dauercollect::platform {
namespace {

/// `sig_atomic_t` volatil e o unico tipo que a linguagem garante ser seguro escrever de
/// dentro de um tratador de sinal e ler fora dele. `std::atomic<bool>` funcionaria na
/// pratica em Linux, mas so este tipo tem a garantia formal.
///
/// Precisa mesmo ser um estatico de escopo de namespace, e nao um estatico local atras de
/// um acessor: o estatico local exigiria uma chamada de funcao dentro do tratador, e nem
/// a inicializacao de estatico local nem a chamada sao operacoes seguras em contexto de
/// sinal. E a excecao legitima a regra de evitar variavel global mutavel.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
volatile std::sig_atomic_t shutdown_flag = 0;

extern "C" void handle_shutdown_signal(int /*signal_number*/) {
  shutdown_flag = 1;
}

} // namespace

auto install_shutdown_handlers() -> void {
  struct ::sigaction action{};
  action.sa_handler = &handle_shutdown_signal;
  ::sigemptyset(&action.sa_mask);

  // Sem SA_RESTART de proposito: o sinal deve interromper uma espera em `poll` ou `read`
  // para que o laco perceba o pedido de parada agora, e nao no fim do proximo timeout.
  action.sa_flags = 0;

  ::sigaction(SIGINT, &action, nullptr);
  ::sigaction(SIGTERM, &action, nullptr);

  // SIGPIPE ignorado: o uplink ja usa MSG_NOSIGNAL, mas um `write` em socket fechado por
  // qualquer outro caminho mataria o processo em vez de virar erro tratavel.
  ::signal(SIGPIPE, SIG_IGN);
}

auto shutdown_requested() noexcept -> bool {
  return shutdown_flag != 0;
}

auto request_shutdown() noexcept -> void {
  shutdown_flag = 1;
}

} // namespace dauercollect::platform
