#pragma once

namespace dauercollect::platform {

/// Instala o tratamento de `SIGINT` e `SIGTERM` para desligamento ordenado.
///
/// O tratador nao faz nada alem de marcar uma flag. Essa e a unica coisa segura de fazer
/// dentro de um sinal: alocar memoria, escrever em stream ou gravar em arquivo de dentro
/// do tratador pode pegar um `malloc` no meio de uma operacao e travar o processo. Quem
/// desliga de fato e o laco principal, que consulta `shutdown_requested()` entre ciclos e
/// termina com a fila num estado consistente.
auto install_shutdown_handlers() -> void;

/// Verdadeiro depois de o processo receber `SIGINT` ou `SIGTERM`.
[[nodiscard]] auto shutdown_requested() noexcept -> bool;

/// Pede o desligamento sem sinal (usado por testes e por erro fatal no laco).
auto request_shutdown() noexcept -> void;

} // namespace dauercollect::platform
