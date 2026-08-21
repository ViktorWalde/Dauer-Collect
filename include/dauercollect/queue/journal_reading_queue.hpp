#pragma once

#include "dauercollect/domain/reading.hpp"
#include "dauercollect/queue/reading_queue.hpp"

#include <cstddef>
#include <deque>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace dauercollect::queue {

/// Fila duravel em arquivo append-only, a fonte de verdade do que falta publicar.
///
/// Desenho, e o porque de cada parte:
///
/// - **Append-only.** Gravar sempre no fim transforma "atualizar a fila" em uma unica
///   escrita sequencial. Uma estrutura atualizada no lugar precisaria de escrita atomica
///   de varios setores para nao deixar a fila inconsistente numa queda de energia; um
///   append so pode terminar completo ou truncado, e truncado e detectavel.
/// - **CRC por registro.** Escrita completa nao e a mesma coisa que escrita integra:
///   cartao SD e eMMC devolvem setor meio gravado depois de queda de energia. O CRC
///   separa "linha valida" de "linha que voltou diferente".
/// - **`ack` como marca separada.** Remover a leitura publicada exigiria reescrever o
///   arquivo a cada confirmacao. Uma marca de uma linha diz "a primeira pendente saiu",
///   e o custo de reescrever fica adiado para a compactacao.
/// - **Compactacao atomica.** O arquivo cresce com as marcas de `ack`; alem de um limite,
///   ele e reescrito so com o que esta pendente, em arquivo temporario, seguido de
///   `rename`. Ou o arquivo novo aparece inteiro, ou o antigo continua valendo.
///
/// Consequencia aceita: `push` confirmado e `ack` gravado sao pontos distintos, entao
/// uma queda entre publicar e confirmar reapresenta a leitura. Isso e a entrega
/// ao-menos-uma-vez do contrato -- duplicata e resolvida por sequencia no consumidor,
/// enquanto perda nao teria conserto.
class JournalReadingQueue final : public ReadingQueue {
public:
  struct Options final {
    /// Arquivo do journal. O arquivo e criado se faltar, mas o diretorio precisa existir
    /// **e ser legivel pelo processo**: com `sync_on_write`, a abertura sincroniza o
    /// diretorio para que o proprio nome do arquivo sobreviva a queda de energia, e isso
    /// exige abri-lo. Um diretorio so com escrita (modo `0300`) permitiria criar o journal
    /// e nao permitiria essa garantia, entao a abertura falha em vez de seguir com uma
    /// durabilidade menor do que a prometida.
    std::filesystem::path path;

    /// Quantas marcas de `ack` acumuladas disparam a compactacao.
    ///
    /// Baixo demais gasta reescrita a toda hora; alto demais deixa o arquivo crescer sem
    /// necessidade. O padrao vale alguns segundos de telemetria, nao horas.
    std::size_t compaction_threshold{1024};

    /// `fsync` a cada registro.
    ///
    /// Ligado por padrao, e o que faz "aceitou a leitura" significar "sobrevive a queda
    /// de energia", nao apenas "chegou no cache do sistema". Desligar troca essa garantia
    /// por vazao e so faz sentido em bancada.
    bool sync_on_write{true};
  };

  /// Abre (ou cria) o journal e reconstroi a fila pendente a partir do disco.
  ///
  /// Lanca `std::runtime_error` se o arquivo nao puder ser aberto ou lido: nao ha fila
  /// utilizavel sem ele, e seguir em memoria escondendo a falha violaria a promessa de
  /// durabilidade justo quando ela importa.
  explicit JournalReadingQueue(Options options);

  JournalReadingQueue(const JournalReadingQueue&) = delete;
  JournalReadingQueue(JournalReadingQueue&&) = delete;
  auto operator=(const JournalReadingQueue&) -> JournalReadingQueue& = delete;
  auto operator=(JournalReadingQueue&&) -> JournalReadingQueue& = delete;
  ~JournalReadingQueue() override;

  auto push(domain::Reading reading) -> void override;
  [[nodiscard]] auto peek() const -> std::optional<domain::Reading> override;
  auto ack(const domain::Reading& reading) -> void override;
  [[nodiscard]] auto depth() const noexcept -> std::size_t override;

  /// Leituras recuperadas do disco na abertura, na ordem em que serao republicadas.
  ///
  /// Serve para realimentar o numerador de sequencia antes de aceitar leitura nova: sem
  /// isso, o processo reiniciado recomecaria a numeracao e o consumidor descartaria
  /// leitura nova achando que e repeticao.
  [[nodiscard]] auto recovered() const -> std::vector<domain::Reading>;

  /// Bytes descartados na abertura por CRC invalido, formato invalido ou truncamento.
  ///
  /// A medida e em **bytes**, e nao em registros, porque o que se corta e o rabo do
  /// arquivo a partir da primeira linha que nao passou: uma escrita interrompida deixa
  /// meia linha, que nao e um registro inteiro, e contar "registros" obrigaria a inventar
  /// um numero para um pedaco que nunca chegou a ser um.
  ///
  /// Numero maior que zero significa queda no meio de uma escrita ou corrupcao real, e e
  /// exatamente o tipo de evento que precisa aparecer no log em vez de ser absorvido.
  [[nodiscard]] auto discarded_on_open() const noexcept -> std::size_t;

private:
  /// `const` porque nao altera o estado do objeto: o que muda e o arquivo do outro lado
  /// do descritor. Marcar como nao-const sugeriria que a fila em memoria mudou junto.
  auto append_line(char marker, std::string_view payload) const -> void;
  auto replay() -> void;
  auto compact() -> void;

  Options options_;
  int descriptor_{-1};
  std::deque<domain::Reading> pending_;
  std::size_t acks_since_compaction_{0};
  std::size_t discarded_on_open_{0};
};

} // namespace dauercollect::queue
