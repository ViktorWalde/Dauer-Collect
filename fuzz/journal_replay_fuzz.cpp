// Alvo: recuperacao da fila duravel a partir de um arquivo arbitrario.
//
// E o alvo mais importante do projeto. O journal e o que sobra no disco depois de queda de
// energia, setor meio gravado, cartao SD cansado ou edicao manual; a abertura precisa lidar
// com qualquer conteudo sem derrubar o coletor e sem perder o que estava integro.
// Propriedades:
//   1. abrir nunca lanca por causa do conteudo (so erro de sistema justificaria);
//   2. o corte e so de rabo: o arquivo depois da abertura e um prefixo do original, ou a
//      forma compactada das leituras recuperadas -- nunca algo novo;
//   3. a recuperacao e idempotente: reabrir nao corta mais nada e devolve as mesmas leituras;
//   4. o append depois da recuperacao cai no lugar certo: push + reabrir devolve o que havia
//      mais a leitura nova, e ack + reabrir devolve o que havia menos a primeira.

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"
#include "dauercollect/platform/crc32.hpp"
#include "dauercollect/queue/journal_reading_queue.hpp"
#include "dauercollect/serialization/reading_json.hpp"
#include "support/fuzz_input.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

using dauercollect::domain::Reading;
using dauercollect::fuzzing::require;
using dauercollect::queue::JournalReadingQueue;

namespace {

/// Diretorio de trabalho deste processo, criado uma vez.
///
/// Preferencia por /dev/shm: o alvo abre e reescreve o arquivo a cada execucao, e em disco
/// de verdade isso limitaria o fuzzer a poucas centenas de execucoes por segundo. O nome
/// leva o pid porque `-fork`/`-jobs` do libFuzzer rodam varios processos em paralelo.
[[nodiscard]] auto work_directory() -> const std::filesystem::path& {
  static const std::filesystem::path directory = [] {
    const std::filesystem::path shm{"/dev/shm"};
    const auto base =
        std::filesystem::is_directory(shm) ? shm : std::filesystem::temp_directory_path();
    auto path = base / ("dauercollect-fuzz-" + std::to_string(::getpid()));
    std::filesystem::create_directories(path);
    return path;
  }();
  return directory;
}

auto write_file(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) -> void {
  std::ofstream output{path, std::ios::binary | std::ios::trunc};
  // Copia para `char` em vez de reinterpret_cast: e teste, o custo nao importa.
  const std::string text(bytes.begin(), bytes.end());
  output.write(text.data(), static_cast<std::streamsize>(text.size()));
}

[[nodiscard]] auto read_file(const std::filesystem::path& path) -> std::string {
  // Por tamanho, e nao por `istreambuf_iterator`: em -O2/-O3 o GCC 14 inlina o iterador ate
  // dentro da libstdc++ e dispara `-Wnull-dereference` la (ver tests/queue_tests.cpp).
  std::ifstream input{path, std::ios::binary | std::ios::ate};
  std::string content(static_cast<std::size_t>(input.tellg()), '\0');
  input.seekg(0);
  input.read(content.data(), static_cast<std::streamsize>(content.size()));
  return content;
}

[[nodiscard]] auto options_for(const std::filesystem::path& path) -> JournalReadingQueue::Options {
  // `sync_on_write` desligado: a propriedade aqui e logica (o que volta do arquivo), e um
  // fsync por execucao tiraria do fuzzer duas ordens de grandeza de velocidade sem provar
  // nada a mais. A garantia de disco e do crash_safety_tests.
  return JournalReadingQueue::Options{
      .path = path, .compaction_threshold = 1U << 20U, .sync_on_write = false};
}

/// Forma compactada esperada: uma linha `P <crc> <registro>` por leitura recuperada.
///
/// Refeita aqui a partir das APIs publicas, e nao copiada da fila: se o formato interno
/// divergir do documentado (docs/MAPA.md, secao 7.3), a propriedade 2 acusa.
[[nodiscard]] auto compacted_form(const std::vector<Reading>& readings) -> std::string {
  std::string text;

  for (const auto& reading : readings) {
    const auto record = dauercollect::serialization::to_journal_record(reading);
    text += std::format("P {:08x} {}\n", dauercollect::platform::crc32(record), record);
  }

  return text;
}

[[nodiscard]] auto fresh_reading(const std::vector<Reading>& existing) -> Reading {
  const auto sequence = existing.empty() ? Reading::Sequence{1} : existing.back().sequence() + 1;
  return Reading{
      dauercollect::domain::Equipment{"fuzz", "replay"}, dauercollect::domain::Spn{190U}, 4242U,
      dauercollect::domain::Timestamp{std::chrono::milliseconds{1'700'000'000'000}}, sequence};
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): nome fixado pela interface do libFuzzer.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  const std::span bytes{data, size};
  const auto path = work_directory() / "queue.journal";
  const auto original = dauercollect::fuzzing::FuzzInput::as_string(bytes);

  std::filesystem::remove(path.string() + ".compact");
  write_file(path, bytes);

  std::vector<Reading> recovered;
  std::size_t discarded = 0;

  try {
    const JournalReadingQueue queue{options_for(path)};
    recovered = queue.recovered();
    discarded = queue.discarded_on_open();
  } catch (const std::exception& error) {
    require(false, std::string{"abrir journal corrompido nao pode lancar: "} + error.what());
  }

  const auto after_open = read_file(path);
  require(discarded <= original.size(), "nao se descarta mais do que o arquivo tinha");

  const bool is_prefix =
      after_open.size() + discarded == original.size() && original.starts_with(after_open);
  require(is_prefix || after_open == compacted_form(recovered),
          "abrir so pode cortar o rabo ou compactar o que foi recuperado");

  // Propriedade 3: idempotencia.
  {
    const JournalReadingQueue again{options_for(path)};
    require(again.discarded_on_open() == 0, "segunda abertura nao corta mais nada");
    require(again.recovered() == recovered, "segunda abertura devolve as mesmas leituras");
  }

  // Propriedade 4a: push depois da recuperacao.
  const auto extra = fresh_reading(recovered);
  {
    JournalReadingQueue queue{options_for(path)};
    queue.push(extra);
  }

  auto expected = recovered;
  expected.push_back(extra);

  {
    JournalReadingQueue queue{options_for(path)};
    require(queue.discarded_on_open() == 0, "push apos recuperar nao deixa rabo invalido");
    require(queue.recovered() == expected, "push apos recuperar volta depois das antigas");

    // Propriedade 4b: ack da frente.
    queue.ack(expected.front());
  }

  expected.erase(expected.begin());

  {
    const JournalReadingQueue queue{options_for(path)};
    require(queue.discarded_on_open() == 0, "ack apos recuperar nao deixa rabo invalido");
    require(queue.recovered() == expected, "ack apos recuperar remove exatamente a frente");
  }

  std::error_code ignored;
  std::filesystem::remove(path, ignored);
  return 0;
}
