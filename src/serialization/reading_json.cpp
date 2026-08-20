#include "dauercollect/serialization/reading_json.hpp"

#include "dauercollect/domain/equipment.hpp"
#include "dauercollect/domain/reading.hpp"
#include "dauercollect/domain/spn.hpp"
#include "dauercollect/domain/timestamp.hpp"
#include "dauercollect/platform/number_scanning.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace dauercollect::serialization {
namespace {

/// Leitor sequencial do formato de registro da fila.
///
/// Mantem posicao propria em vez de devolver sub-views encadeadas: cada `read_*` avanca
/// o cursor e devolve vazio na primeira divergencia, e o chamador so precisa checar o
/// resultado, nunca recalcular offset.
class RecordScanner final {
public:
  explicit RecordScanner(std::string_view text) noexcept : text_{text} {}

  auto skip_whitespace() noexcept -> void {
    while (position_ < text_.size() && is_whitespace(text_[position_])) {
      ++position_;
    }
  }

  /// Consome exatamente `expected`, se for o proximo caractere significativo.
  [[nodiscard]] auto consume(char expected) noexcept -> bool {
    skip_whitespace();

    if (position_ >= text_.size() || text_[position_] != expected) {
      return false;
    }

    ++position_;
    return true;
  }

  /// String JSON simples: sem escape, sem caractere de controle.
  [[nodiscard]] auto read_string() -> std::optional<std::string> {
    if (!consume('"')) {
      return std::nullopt;
    }

    const std::size_t start = position_;

    while (position_ < text_.size() && text_[position_] != '"') {
      const char character = text_[position_];

      // Um `\` aqui significa que a linha nao foi escrita por este projeto (o dominio
      // proibe o caractere na identidade). Tratar como corrupcao e mais seguro do que
      // implementar um desescape que nunca teria entrada legitima para exercitar.
      if (character == '\\' || static_cast<unsigned char>(character) < 0x20U) {
        return std::nullopt;
      }

      ++position_;
    }

    if (position_ >= text_.size()) {
      return std::nullopt;
    }

    std::string value{text_.substr(start, position_ - start)};
    ++position_;
    return value;
  }

  /// Inteiro sem sinal, sem `+`, sem zero a esquerda, sem parte fracionaria.
  [[nodiscard]] auto read_unsigned() noexcept -> std::optional<std::uint64_t> {
    skip_whitespace();

    const auto scanned = platform::scan_unsigned(text_.substr(position_));

    if (!scanned.has_value()) {
      return std::nullopt;
    }

    position_ += scanned->length;

    if (position_ < text_.size() &&
        (text_[position_] == '.' || text_[position_] == 'e' || text_[position_] == 'E')) {
      return std::nullopt;
    }

    return scanned->value;
  }

  /// Verdadeiro quando so resta espaco em branco.
  [[nodiscard]] auto at_end() noexcept -> bool {
    skip_whitespace();
    return position_ >= text_.size();
  }

private:
  [[nodiscard]] static auto is_whitespace(char character) noexcept -> bool {
    return character == ' ' || character == '\t' || character == '\n' || character == '\r';
  }

  std::string_view text_;
  std::size_t position_{0};
};

/// Campos crus de um registro, antes de virarem tipos de dominio.
struct RecordFields final {
  std::optional<std::string> fleet;
  std::optional<std::string> equipment;
  std::optional<std::uint64_t> spn;
  std::optional<std::uint64_t> raw_value;
  std::optional<std::string> timestamp;
  std::optional<std::uint64_t> sequence;
};

/// Guarda um campo; recusa a chave repetida em vez de deixar a ultima ocorrencia vencer.
template <typename Field, typename Value>
[[nodiscard]] auto store(Field& field, Value&& value) -> bool {
  // Valor ausente e chave repetida sao a mesma resposta: parar na primeira divergencia,
  // em vez de deixar a ultima ocorrencia vencer ou adiar a falha para o fim.
  if (field.has_value() || !value.has_value()) {
    return false;
  }

  field = std::forward<Value>(value);
  return true;
}

[[nodiscard]] auto read_field(RecordScanner& scanner, RecordFields& fields) -> bool {
  const auto key = scanner.read_string();

  if (!key.has_value() || !scanner.consume(':')) {
    return false;
  }

  if (*key == "fleet") {
    return store(fields.fleet, scanner.read_string());
  }

  if (*key == "equipment") {
    return store(fields.equipment, scanner.read_string());
  }

  if (*key == "timestamp") {
    return store(fields.timestamp, scanner.read_string());
  }

  if (*key == "spn") {
    return store(fields.spn, scanner.read_unsigned());
  }

  if (*key == "raw_value") {
    return store(fields.raw_value, scanner.read_unsigned());
  }

  if (*key == "sequence") {
    return store(fields.sequence, scanner.read_unsigned());
  }

  // Chave desconhecida nao e ignorada: em um formato que so este projeto escreve, ela
  // indica versao diferente ou adulteracao, e seguir em frente publicaria um dado que
  // ninguem validou.
  return false;
}

} // namespace

auto to_mqtt_payload(const domain::Reading& reading) -> std::string {
  return std::format(R"({{"spn":{},"raw_value":{},"timestamp":"{}","sequence":{}}})",
                     reading.spn().value(), reading.raw_value(),
                     domain::format_iso8601_utc(reading.timestamp()), reading.sequence());
}

auto to_journal_record(const domain::Reading& reading) -> std::string {
  // Sem escape de string: `Equipment` so aceita `[A-Za-z0-9._-]`, e o timestamp vem de
  // `format_iso8601_utc`. A seguranca do JSON vem do invariante do dominio, validado uma
  // vez na construcao, em vez de um escape repetido em cada gravacao.
  return std::format(
      R"({{"fleet":"{}","equipment":"{}","spn":{},"raw_value":{},"timestamp":"{}","sequence":{}}})",
      reading.equipment().fleet(), reading.equipment().id(), reading.spn().value(),
      reading.raw_value(), domain::format_iso8601_utc(reading.timestamp()), reading.sequence());
}

auto parse_journal_record(std::string_view record) -> std::optional<domain::Reading> {
  RecordScanner scanner{record};
  RecordFields fields;

  if (!scanner.consume('{')) {
    return std::nullopt;
  }

  if (!read_field(scanner, fields)) {
    return std::nullopt;
  }

  while (scanner.consume(',')) {
    if (!read_field(scanner, fields)) {
      return std::nullopt;
    }
  }

  if (!scanner.consume('}') || !scanner.at_end()) {
    return std::nullopt;
  }

  // Cada campo e conferido aqui, e nao dentro de um auxiliar: um `has_all_fields()`
  // separado esconderia a garantia do compilador e das ferramentas de analise, que
  // deixariam de enxergar a ligacao entre a checagem e os acessos logo abaixo.
  if (!fields.fleet.has_value() || !fields.equipment.has_value() || !fields.spn.has_value() ||
      !fields.raw_value.has_value() || !fields.timestamp.has_value() ||
      !fields.sequence.has_value()) {
    return std::nullopt;
  }

  const auto timestamp = domain::parse_iso8601_utc(fields.timestamp.value());

  if (!timestamp.has_value() ||
      fields.spn.value() > std::numeric_limits<domain::Spn::Value>::max()) {
    return std::nullopt;
  }

  try {
    return domain::Reading{
        domain::Equipment{fields.fleet.value(), fields.equipment.value()},
        domain::Spn{static_cast<domain::Spn::Value>(fields.spn.value())},
        fields.raw_value.value(),
        timestamp.value(),
        fields.sequence.value(),
    };
  } catch (const std::invalid_argument&) {
    // Identidade invalida em disco e a mesma classe de problema que JSON malformado:
    // linha corrompida. Traduzir para `nullopt` mantem o contrato "leitura ruim nao
    // lanca", e evita que um byte trocado no arquivo derrube o coletor no boot.
    return std::nullopt;
  }
}

} // namespace dauercollect::serialization
