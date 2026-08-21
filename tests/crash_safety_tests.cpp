#include "dauercollect/domain/reading.hpp"
#include "dauercollect/queue/journal_reading_queue.hpp"
#include "support/reading_fixtures.hpp"
#include "support/temporary_directory.hpp"
#include "support/test_harness.hpp"

#include <algorithm>
#include <array>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

using dauercollect::domain::Reading;
using dauercollect::queue::JournalReadingQueue;
using dauercollect::testing::sample_reading;
using dauercollect::testing::TemporaryDirectory;
using dauercollect::testing::TestRunner;

namespace {

/// Quantas confirmacoes o processo pai espera antes de matar o filho.
///
/// Variar entre rodadas move o instante da morte para pontos diferentes do arquivo. Um
/// unico ponto fixo testaria uma unica posicao de escrita e poderia passar por sorte.
constexpr std::array<std::size_t, 4> kill_after{3, 17, 41, 96};

/// Grava no journal ate ser morto, avisando o pai a cada `push` confirmado.
///
/// A ordem importa: o aviso so sai *depois* de `push` retornar. E isso que da sentido ao
/// teste -- toda sequencia que o pai leu foi aceita pela fila, e portanto nao pode ter
/// sumido, aconteca o que acontecer com o processo em seguida.
[[noreturn]] auto run_writer(const std::filesystem::path& journal, int notify_descriptor) -> void {
  JournalReadingQueue queue{JournalReadingQueue::Options{
      .path = journal, .compaction_threshold = 1024, .sync_on_write = true}};

  for (Reading::Sequence sequence = 1;; ++sequence) {
    queue.push(sample_reading(sequence));

    const auto confirmed = static_cast<std::uint64_t>(sequence);
    const auto written = ::write(notify_descriptor, &confirmed, sizeof(confirmed));

    if (std::cmp_not_equal(written, sizeof(confirmed))) {
      std::_Exit(EXIT_FAILURE);
    }
  }
}

/// Le exatamente `count` confirmacoes do filho; devolve a ultima sequencia confirmada.
[[nodiscard]] auto await_confirmations(int notify_descriptor, std::size_t count) -> std::uint64_t {
  std::uint64_t last = 0;

  for (std::size_t index = 0; index < count; ++index) {
    std::array<char, sizeof(std::uint64_t)> buffer{};
    std::size_t received = 0;

    while (received < buffer.size()) {
      const auto remaining = std::span{buffer}.subspan(received);
      const auto result = ::read(notify_descriptor, remaining.data(), remaining.size());

      // Zero significa que o filho morreu antes de confirmar o que o pai pediu. Devolver
      // o que ja foi confirmado mantem a verificacao honesta: o teste checa exatamente as
      // leituras que a fila aceitou, nem uma a mais.
      if (result <= 0) {
        return last;
      }

      received += static_cast<std::size_t>(result);
    }

    std::uint64_t confirmed = 0;
    std::memcpy(&confirmed, buffer.data(), buffer.size());
    last = confirmed;
  }

  return last;
}

/// Uma rodada: grava, mata com SIGKILL em voo, reabre e confere.
auto run_one_round(TestRunner& runner, std::size_t confirmations) -> void {
  const TemporaryDirectory directory;
  const auto journal = directory.file("crash.journal");

  std::array<int, 2> channel{};

  if (::pipe(channel.data()) != 0) {
    runner.expect(false, "nao foi possivel criar o canal de confirmacao");
    return;
  }

  const ::pid_t child = ::fork();

  if (child < 0) {
    ::close(channel[0]);
    ::close(channel[1]);
    runner.expect(false, "nao foi possivel criar o processo de escrita");
    return;
  }

  if (child == 0) {
    ::close(channel[0]);

    try {
      run_writer(journal, channel[1]);
    } catch (...) {
      // `_Exit` e nao `exit`: no filho, rodar destrutores globais herdados do pai (e os
      // buffers de saida duplicados pelo fork) produziria efeito colateral duplicado.
      std::_Exit(EXIT_FAILURE);
    }
  }

  ::close(channel[1]);

  const auto last_confirmed = await_confirmations(channel[0], confirmations);

  // SIGKILL, e nao SIGTERM: o processo nao recebe chance de fechar arquivo, esvaziar
  // buffer ou rodar destrutor. E o mais proximo de queda de energia que se consegue sem
  // desligar a maquina de verdade -- com a ressalva de que o cache do sistema sobrevive a
  // morte do processo, entao este teste prova a durabilidade contra queda do processo, e
  // o `fsync` a estende para queda de energia.
  ::kill(child, SIGKILL);

  int status = 0;
  ::waitpid(child, &status, 0);
  ::close(channel[0]);

  runner.expect(WIFSIGNALED(status) != 0 && WTERMSIG(status) == SIGKILL,
                "o processo de escrita deve ter morrido por SIGKILL, e nao terminado sozinho");
  runner.expect(last_confirmed >= confirmations,
                std::format("o filho deve ter confirmado ao menos {} leituras", confirmations));

  JournalReadingQueue reopened{JournalReadingQueue::Options{
      .path = journal, .compaction_threshold = 1024, .sync_on_write = true}};
  const auto recovered = reopened.recovered();

  // A promessa nao e "o arquivo esta identico": e "nada confirmado sumiu". Uma leitura a
  // mais (a escrita que estava em voo e chegou a completar) e aceitavel; uma a menos e a
  // falha que este projeto existe para impedir.
  runner.expect(recovered.size() >= last_confirmed,
                std::format("apos SIGKILL, {} confirmadas deviam sobreviver, sobraram {}",
                            last_confirmed, recovered.size()));

  bool every_confirmation_survived = true;

  for (std::uint64_t sequence = 1; sequence <= last_confirmed; ++sequence) {
    if (sequence > recovered.size() || !(recovered[sequence - 1] == sample_reading(sequence))) {
      every_confirmation_survived = false;
      break;
    }
  }

  runner.expect(every_confirmation_survived,
                "toda leitura confirmada deve voltar do disco, na ordem e com o mesmo conteudo");

  // O arquivo cortado precisa continuar utilizavel: o processo que reinicia grava em
  // seguida, e essa gravacao tem de sobreviver ao proximo boot.
  reopened.push(sample_reading(last_confirmed + 1000));

  const JournalReadingQueue again{JournalReadingQueue::Options{
      .path = journal, .compaction_threshold = 1024, .sync_on_write = true}};
  runner.expect(again.depth() == recovered.size() + 1,
                "gravacao apos a recuperacao deve sobreviver ao reinicio seguinte");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  for (const auto confirmations : kill_after) {
    runner.run("fila duravel sobrevive a SIGKILL em voo",
               [confirmations](TestRunner& inner) { run_one_round(inner, confirmations); });
  }

  return runner.report();
}
