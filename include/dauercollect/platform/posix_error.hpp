#pragma once

#include <cerrno>

namespace dauercollect::platform {

/// Verdadeiro quando `error` significa "sem dado agora" em socket nao bloqueante.
///
/// A especificacao POSIX permite que `EAGAIN` e `EWOULDBLOCK` sejam o mesmo valor, e em
/// Linux sao. Escrever `error == EAGAIN || error == EWOULDBLOCK` fica correto em todo
/// lugar, mas em Linux vira uma comparacao repetida que o `-Wlogical-op` reprova -- e
/// este projeto compila com aviso como erro. O `#if` resolve nos dois mundos: mantem a
/// checagem dupla onde os valores diferem e some com a redundancia onde nao diferem.
[[nodiscard]] constexpr auto is_would_block(int error) noexcept -> bool {
#if EAGAIN == EWOULDBLOCK
  return error == EAGAIN;
#else
  return error == EAGAIN || error == EWOULDBLOCK;
#endif
}

} // namespace dauercollect::platform
