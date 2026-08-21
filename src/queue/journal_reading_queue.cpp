#include "dauercollect/queue/journal_reading_queue.hpp"

#include "dauercollect/domain/reading.hpp"
#include "dauercollect/platform/crc32.hpp"
#include "dauercollect/platform/number_scanning.hpp"
#include "dauercollect/serialization/reading_json.hpp"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

namespace dauercollect::queue {
namespace {

/// Marca de uma leitura enfileirada; o resto da linha e o registro JSON.
constexpr char push_marker = 'P';

/// Marca de confirmacao: a primeira leitura pendente saiu da fila.
///
/// Nao carrega qual leitura foi confirmada porque nao precisa: o contrato da porta so
/// permite confirmar a leitura devolvida por `peek()`, que e sempre a primeira. Guardar a
/// leitura de novo dobraria o arquivo para repetir o que a posicao ja diz.
constexpr char ack_marker = 'A';

/// Digitos hexadecimais do CRC gravado em cada linha de `push`.
constexpr std::size_t crc_digits = 8;

constexpr std::size_t read_buffer_size = std::size_t{64} * 1024;

[[nodiscard]] auto describe_errno(std::string_view action, const std::filesystem::path& path)
    -> std::string {
  return std::format("{} falhou em '{}': {}", action, path.string(), std::strerror(errno));
}

/// Escreve tudo, ou lanca.
///
/// `write` tem permissao de gravar menos bytes do que foi pedido, sem que isso seja erro.
/// Tratar o retorno como "gravou tudo" e o jeito classico de produzir arquivo truncado
/// que so aparece meses depois, sob carga.
auto write_all(int descriptor, std::string_view data, const std::filesystem::path& path) -> void {
  std::size_t written = 0;

  while (written < data.size()) {
    const auto remaining = data.substr(written);
    const auto result = ::write(descriptor, remaining.data(), remaining.size());

    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }

      throw std::runtime_error{describe_errno("write", path)};
    }

    written += static_cast<std::size_t>(result);
  }
}

/// Forca o `rename` da compactacao a ficar duravel.
///
/// Um `rename` so e visivel apos a queda se o *diretorio* tiver sido sincronizado; sem
/// isto, a compactacao poderia deixar a fila apontando para um nome que ainda nao existe
/// em disco.
auto sync_directory(const std::filesystem::path& file_path) -> void {
  const auto directory =
      file_path.parent_path().empty() ? std::filesystem::path{"."} : file_path.parent_path();
  const int descriptor = ::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);

  if (descriptor < 0) {
    throw std::runtime_error{describe_errno("open do diretorio", directory)};
  }

  const int result = ::fsync(descriptor);
  ::close(descriptor);

  if (result != 0) {
    throw std::runtime_error{describe_errno("fsync do diretorio", directory)};
  }
}

[[nodiscard]] auto parse_crc(std::string_view text) noexcept -> std::optional<std::uint32_t> {
  std::uint32_t value = 0;

  // Exige os oito digitos: o CRC e gravado com largura fixa, e aceitar menos deixaria uma
  // linha truncada no meio do campo parecer bem formada.
  if (text.size() != crc_digits || !platform::parse_fixed_hex(text, value)) {
    return std::nullopt;
  }

  return value;
}

/// Monta a linha de `push`: `P <crc> <json>`.
[[nodiscard]] auto format_push_line(std::string_view payload) -> std::string {
  return std::format("{} {:08x} {}\n", push_marker, platform::crc32(payload), payload);
}

/// Decodifica uma linha de `push`: `P <crc> <json>`.
[[nodiscard]] auto parse_push_line(std::string_view line) -> std::optional<domain::Reading> {
  constexpr std::size_t prefix_size = 2 + crc_digits + 1; // "P " + crc + " "

  if (line.size() <= prefix_size || line[0] != push_marker || line[1] != ' ' ||
      line[prefix_size - 1] != ' ') {
    return std::nullopt;
  }

  const auto expected_crc = parse_crc(line.substr(2, crc_digits));
  const auto payload = line.substr(prefix_size);

  // O CRC vem antes do parse de proposito: sem ele, uma linha corrompida que por acaso
  // continua sendo JSON valido viraria uma leitura silenciosamente errada.
  if (!expected_crc.has_value() || platform::crc32(payload) != *expected_crc) {
    return std::nullopt;
  }

  return serialization::parse_journal_record(payload);
}

} // namespace

JournalReadingQueue::JournalReadingQueue(Options options)
    // `options_` e inicializado antes de `descriptor_` pela ordem de declaracao na
    // classe, entao o caminho ja esta disponivel aqui.
    : options_{std::move(options)},
      descriptor_{::open(options_.path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644)} {
  if (descriptor_ < 0) {
    throw std::runtime_error{describe_errno("open do journal", options_.path)};
  }

  try {
    // O arquivo pode ter acabado de ser criado por este `open`. Um `O_CREAT` deixa a
    // entrada nova no cache do diretorio, nao em disco: sem este `fsync`, uma queda de
    // energia logo apos o primeiro `push` levaria junto o proprio nome do journal, e a
    // fila perderia leituras que ela ja tinha confirmado como duraveis. O custo e um
    // `fsync` por abertura, e nao por registro.
    if (options_.sync_on_write) {
      sync_directory(options_.path);
    }

    replay();
  } catch (...) {
    ::close(descriptor_);
    descriptor_ = -1;
    throw;
  }
}

JournalReadingQueue::~JournalReadingQueue() {
  if (descriptor_ >= 0) {
    ::close(descriptor_);
  }
}

auto JournalReadingQueue::append_line(char marker, std::string_view payload) const -> void {
  const std::string line =
      marker == push_marker ? format_push_line(payload) : std::format("{}\n", marker);

  write_all(descriptor_, line, options_.path);

  if (options_.sync_on_write && ::fsync(descriptor_) != 0) {
    throw std::runtime_error{describe_errno("fsync do journal", options_.path)};
  }
}

auto JournalReadingQueue::push(domain::Reading reading) -> void {
  // Grava antes de aceitar em memoria. Na ordem inversa, uma falha de disco deixaria a
  // leitura viva apenas no processo, e a fila mentiria sobre ser duravel ate a proxima
  // queda.
  append_line(push_marker, serialization::to_journal_record(reading));
  pending_.push_back(std::move(reading));
}

auto JournalReadingQueue::peek() const -> std::optional<domain::Reading> {
  if (pending_.empty()) {
    return std::nullopt;
  }

  return pending_.front();
}

auto JournalReadingQueue::ack(const domain::Reading& reading) -> void {
  // Mesma regra da fila em memoria: so a frente sai, e so se for a mesma leitura. Um
  // `ack` que nao casa e ignorado em vez de descartar a frente, porque descartar
  // perderia uma leitura aceita -- o unico erro que este projeto trata como inaceitavel.
  if (pending_.empty() || !(pending_.front() == reading)) {
    return;
  }

  append_line(ack_marker, {});
  pending_.pop_front();
  ++acks_since_compaction_;

  if (acks_since_compaction_ >= options_.compaction_threshold) {
    compact();
  }
}

auto JournalReadingQueue::depth() const noexcept -> std::size_t {
  return pending_.size();
}

auto JournalReadingQueue::recovered() const -> std::vector<domain::Reading> {
  return {pending_.begin(), pending_.end()};
}

auto JournalReadingQueue::discarded_on_open() const noexcept -> std::size_t {
  return discarded_on_open_;
}

auto JournalReadingQueue::replay() -> void {
  if (::lseek(descriptor_, 0, SEEK_SET) < 0) {
    throw std::runtime_error{describe_errno("lseek do journal", options_.path)};
  }

  std::string pending_text;
  std::array<char, read_buffer_size> buffer{};

  // Deslocamento do fim da ultima linha aceita. Tudo depois dele e sobra de uma escrita
  // interrompida (ou corrupcao) e sera cortado do arquivo.
  std::size_t valid_offset = 0;
  std::size_t acks_replayed = 0;
  bool stop_replay = false;

  while (!stop_replay) {
    const auto result = ::read(descriptor_, buffer.data(), buffer.size());

    if (result < 0) {
      if (errno == EINTR) {
        continue;
      }

      throw std::runtime_error{describe_errno("read do journal", options_.path)};
    }

    if (result == 0) {
      break;
    }

    pending_text.append(buffer.data(), static_cast<std::size_t>(result));

    std::size_t line_start = 0;

    while (true) {
      const auto newline = pending_text.find('\n', line_start);

      if (newline == std::string::npos) {
        break;
      }

      const std::string_view line =
          std::string_view{pending_text}.substr(line_start, newline - line_start);

      if (line.size() == 1 && line[0] == ack_marker) {
        if (pending_.empty()) {
          // Confirmacao sem leitura correspondente so aparece se o arquivo foi editado ou
          // corrompido. Continuar aplicaria a marca a uma leitura errada mais adiante.
          stop_replay = true;
          break;
        }

        pending_.pop_front();
        ++acks_replayed;
      } else {
        auto reading = parse_push_line(line);

        if (!reading.has_value()) {
          stop_replay = true;
          break;
        }

        pending_.push_back(*std::move(reading));
      }

      line_start = newline + 1;
      valid_offset += line.size() + 1;
    }

    if (stop_replay) {
      break;
    }

    pending_text.erase(0, line_start);
  }

  const auto file_size = ::lseek(descriptor_, 0, SEEK_END);

  if (file_size < 0) {
    throw std::runtime_error{describe_errno("lseek do journal", options_.path)};
  }

  const auto file_size_bytes = static_cast<std::size_t>(file_size);

  // Cortar o rabo invalido e o que torna a recuperacao idempotente: sem isso, o proximo
  // append ficaria depois de uma linha quebrada, e toda abertura futura pararia no mesmo
  // ponto, descartando tudo o que foi gravado depois da queda.
  if (file_size_bytes > valid_offset) {
    discarded_on_open_ = file_size_bytes - valid_offset;

    if (::ftruncate(descriptor_, static_cast<::off_t>(valid_offset)) != 0) {
      throw std::runtime_error{describe_errno("ftruncate do journal", options_.path)};
    }

    if (::lseek(descriptor_, 0, SEEK_END) < 0) {
      throw std::runtime_error{describe_errno("lseek do journal", options_.path)};
    }
  }

  // Compactar na abertura so quando ha o que compactar. As marcas de `ack` ja aplicadas
  // sao peso morto no arquivo, e sem esta limpeza reinicios sucessivos herdariam o
  // historico inteiro para sempre. Um journal so de pendentes ja esta na forma minima, e
  // reescreve-lo custaria uma copia completa a cada boot sem ganhar nada.
  if (acks_replayed > 0) {
    compact();
  }
}

auto JournalReadingQueue::compact() -> void {
  const auto temporary_path = std::filesystem::path{options_.path}.concat(".compact");
  const int temporary_descriptor =
      ::open(temporary_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);

  if (temporary_descriptor < 0) {
    throw std::runtime_error{describe_errno("open do journal temporario", temporary_path)};
  }

  try {
    for (const auto& reading : pending_) {
      write_all(temporary_descriptor, format_push_line(serialization::to_journal_record(reading)),
                temporary_path);
    }

    // O conteudo novo precisa estar em disco *antes* do rename. Na ordem inversa, uma
    // queda entre as duas operacoes deixaria o nome definitivo apontando para um arquivo
    // vazio, e a fila perderia tudo o que estava pendente.
    if (::fsync(temporary_descriptor) != 0) {
      throw std::runtime_error{describe_errno("fsync do journal temporario", temporary_path)};
    }
  } catch (...) {
    ::close(temporary_descriptor);
    std::filesystem::remove(temporary_path);
    throw;
  }

  ::close(temporary_descriptor);

  std::error_code error;
  std::filesystem::rename(temporary_path, options_.path, error);

  if (error) {
    std::filesystem::remove(temporary_path);
    throw std::runtime_error{std::format("rename do journal falhou em '{}': {}",
                                         options_.path.string(), error.message())};
  }

  sync_directory(options_.path);

  // O descritor antigo ainda aponta para o arquivo substituido (agora sem nome). Reabrir
  // e obrigatorio: continuar escrevendo no antigo gravaria em um arquivo que ninguem mais
  // vai ler.
  ::close(descriptor_);
  descriptor_ = ::open(options_.path.c_str(), O_RDWR | O_APPEND | O_CLOEXEC, 0644);

  if (descriptor_ < 0) {
    throw std::runtime_error{describe_errno("reopen do journal", options_.path)};
  }

  acks_since_compaction_ = 0;
}

} // namespace dauercollect::queue
