#include "dauercollect/domain/reading.hpp"
#include "dauercollect/queue/in_memory_reading_queue.hpp"
#include "dauercollect/queue/journal_reading_queue.hpp"
#include "dauercollect/queue/reading_queue.hpp"
#include "dauercollect/serialization/reading_json.hpp"
#include "support/reading_fixtures.hpp"
#include "support/temporary_directory.hpp"
#include "support/test_harness.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <stdexcept>
#include <string>

using dauercollect::testing::sample_reading;
using dauercollect::testing::TemporaryDirectory;
using dauercollect::testing::TestRunner;

namespace {

using dauercollect::queue::JournalReadingQueue;

[[nodiscard]] auto journal_options(const TemporaryDirectory& directory,
                                   std::size_t compaction_threshold = 1024)
    -> JournalReadingQueue::Options {
  // `sync_on_write` desligado nos testes de logica: o que se verifica ali e o formato e a
  // recuperacao, e um `fsync` por registro tornaria a suite lenta sem provar nada a mais.
  // O teste de queda real, que precisa da garantia, roda em processo separado.
  return JournalReadingQueue::Options{.path = directory.file("queue.journal"),
                                      .compaction_threshold = compaction_threshold,
                                      .sync_on_write = false};
}

/// Contrato comum das duas filas, aplicado a qualquer implementacao da porta.
///
/// Escrito uma vez e rodado duas: e o que impede a fila em memoria e a duravel de
/// divergirem em silencio, que arruinaria seu uso como substitutas uma da outra nos
/// testes das camadas de cima.
auto check_queue_contract(TestRunner& runner, dauercollect::queue::ReadingQueue& queue,
                          const std::string& label) -> void {
  runner.expect(queue.depth() == 0, label + ": fila nova deve estar vazia");
  runner.expect(!queue.peek().has_value(), label + ": fila vazia nao deve entregar leitura");

  queue.push(sample_reading(1));
  queue.push(sample_reading(2));

  runner.expect(queue.depth() == 2, label + ": push deve aumentar a profundidade");
  runner.expect(queue.peek() == sample_reading(1), label + ": peek deve devolver a mais antiga");
  runner.expect(queue.depth() == 2, label + ": peek nao pode remover da fila");

  queue.ack(sample_reading(1));
  runner.expect(queue.depth() == 1, label + ": ack deve remover a leitura confirmada");
  runner.expect(queue.peek() == sample_reading(2), label + ": a proxima pendente deve avancar");

  // Confirmar algo que nao esta na frente e sintoma de erro do chamador. A fila mantem a
  // leitura pendente em vez de descartar a errada: duplicata tem conserto, perda nao.
  queue.ack(sample_reading(99));
  runner.expect(queue.depth() == 1, label + ": ack fora de ordem nao pode descartar leitura");

  queue.ack(sample_reading(2));
  runner.expect(queue.depth() == 0, label + ": fila deve esvaziar apos confirmar tudo");
}

auto in_memory_queue_follows_the_contract(TestRunner& runner) -> void {
  dauercollect::queue::InMemoryReadingQueue queue;
  check_queue_contract(runner, queue, "memoria");
}

auto journal_queue_follows_the_contract(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  JournalReadingQueue queue{journal_options(directory)};
  check_queue_contract(runner, queue, "journal");
}

auto journal_survives_reopening(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory);

  {
    JournalReadingQueue queue{options};
    queue.push(sample_reading(1));
    queue.push(sample_reading(2));
    queue.push(sample_reading(3));
    queue.ack(sample_reading(1));
  }

  const JournalReadingQueue reopened{options};

  runner.expect(reopened.depth() == 2, "reabrir deve recuperar exatamente o que ficou pendente");
  runner.expect(reopened.peek() == sample_reading(2), "a ordem das pendentes deve ser preservada");
  runner.expect(reopened.recovered().size() == 2,
                "recovered deve expor as pendentes para realimentar a sequencia");
  runner.expect(reopened.discarded_on_open() == 0,
                "fechamento limpo nao pode deixar residuo no arquivo");
}

auto journal_discards_a_torn_write_and_keeps_the_rest(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory);

  {
    JournalReadingQueue queue{options};
    queue.push(sample_reading(1));
    queue.push(sample_reading(2));
  }

  // Simula a queda de energia no meio da terceira gravacao: metade da linha chegou ao
  // disco, sem o fim de linha.
  {
    std::ofstream torn{options.path, std::ios::binary | std::ios::app};
    torn << R"(P 1234abcd {"fleet":"fazenda-nor)";
  }

  JournalReadingQueue reopened{options};

  runner.expect(reopened.depth() == 2, "escrita interrompida nao pode levar junto o que ja estava");
  runner.expect(reopened.discarded_on_open() > 0, "o residuo truncado deve ser contabilizado");

  // A recuperacao precisa ser idempotente: o arquivo foi cortado, entao uma segunda
  // abertura nao pode encontrar residuo nenhum nem parar antes do fim.
  reopened.push(sample_reading(3));

  const JournalReadingQueue again{options};
  runner.expect(again.depth() == 3, "gravacao apos a recuperacao deve sobreviver ao proximo boot");
  runner.expect(again.discarded_on_open() == 0, "o corte do residuo deve ser definitivo");
}

auto journal_rejects_a_record_with_a_flipped_byte(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory);

  {
    JournalReadingQueue queue{options};
    queue.push(sample_reading(1));
    queue.push(sample_reading(2));
  }

  // Corrompe um byte do payload da segunda linha, mantendo o comprimento e o fim de
  // linha. So o CRC pega esse caso: o JSON continua valido, e o valor bruto vira outro.
  std::string content;
  {
    // Leitura por tamanho, e nao por `istreambuf_iterator`: em -O3 o GCC 14 inlina o
    // caminho do iterador ate dentro da libstdc++ e dispara `-Wnull-dereference` la,
    // sobre codigo que nao e deste repositorio. Com `-Werror` isso reprova o preset
    // release inteiro. `seekg`/`read` faz a mesma coisa sem passar por esse caminho.
    std::ifstream input{options.path, std::ios::binary | std::ios::ate};
    content.resize(static_cast<std::size_t>(input.tellg()));
    input.seekg(0);
    input.read(content.data(), static_cast<std::streamsize>(content.size()));
  }

  const auto second_line = content.find('\n') + 1;
  const auto target = content.find("\"raw_value\":", second_line) + 12;
  content[target] = content[target] == '9' ? '1' : '9';

  {
    std::ofstream output{options.path, std::ios::binary | std::ios::trunc};
    output << content;
  }

  const JournalReadingQueue reopened{options};

  runner.expect(reopened.depth() == 1, "registro com byte trocado deve ser descartado");
  runner.expect(reopened.peek() == sample_reading(1),
                "o registro integro anterior deve continuar valendo");
  runner.expect(reopened.discarded_on_open() > 0, "a corrupcao deve ser contabilizada");
}

auto journal_compacts_without_losing_pending_readings(TestRunner& runner) -> void {
  const TemporaryDirectory directory;
  const auto options = journal_options(directory, 4);

  JournalReadingQueue queue{options};

  for (dauercollect::domain::Reading::Sequence sequence = 1; sequence <= 10; ++sequence) {
    queue.push(sample_reading(sequence));
  }

  const auto size_before = std::filesystem::file_size(options.path);

  for (dauercollect::domain::Reading::Sequence sequence = 1; sequence <= 8; ++sequence) {
    queue.ack(sample_reading(sequence));
  }

  const auto size_after = std::filesystem::file_size(options.path);

  runner.expect(size_after < size_before,
                "compactacao deve encolher o arquivo, e nao so parar de crescer");
  runner.expect(queue.depth() == 2, "compactacao nao pode alterar o que esta pendente");

  // O descritor foi trocado pela compactacao; escrever depois dela precisa continuar
  // caindo no arquivo que a proxima abertura vai ler.
  queue.push(sample_reading(11));

  const JournalReadingQueue reopened{options};
  runner.expect(reopened.depth() == 3, "escrita apos a compactacao deve sobreviver ao reinicio");
  runner.expect(reopened.peek() == sample_reading(9),
                "a primeira pendente apos a compactacao deve ser preservada");
}

auto journal_refuses_an_unusable_path(TestRunner& runner) -> void {
  runner.expect_throws<std::runtime_error>(
      [] {
        return JournalReadingQueue{
            JournalReadingQueue::Options{.path = "/caminho/que/nao/existe/queue.journal",
                                         .compaction_threshold = 1024,
                                         .sync_on_write = false}};
      },
      "journal inacessivel deve falhar na abertura, nao virar fila so em memoria");
}

} // namespace

auto main() -> int {
  TestRunner runner;

  runner.run("fila em memoria cumpre o contrato", in_memory_queue_follows_the_contract);
  runner.run("fila duravel cumpre o mesmo contrato", journal_queue_follows_the_contract);
  runner.run("journal recupera pendentes ao reabrir", journal_survives_reopening);
  runner.run("journal descarta escrita interrompida",
             journal_discards_a_torn_write_and_keeps_the_rest);
  runner.run("journal rejeita byte trocado pelo CRC", journal_rejects_a_record_with_a_flipped_byte);
  runner.run("journal compacta sem perder pendentes",
             journal_compacts_without_losing_pending_readings);
  runner.run("journal falha em caminho inacessivel", journal_refuses_an_unusable_path);

  return runner.report();
}
