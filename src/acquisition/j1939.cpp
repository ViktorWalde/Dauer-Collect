/// Responsibility: Decode 29-bit SAE J1939 CAN identifiers and extract raw little-endian SPN
/// values for supported broadcast PGNs while filtering unavailable and sensor-error markers.
/// Role: specialist
/// Orchestrated by: acquisition/socketcan_reading_source, acquisition/simulated_reading_source
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Acquisition

#include "dauercollect/acquisition/j1939.hpp"

#include "dauercollect/domain/spn.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace dauercollect::acquisition {
namespace {

constexpr std::uint32_t identifier_mask = 0x1FFFFFFFU; // 29 bits
constexpr std::uint32_t priority_shift = 26U;
constexpr std::uint32_t page_bits_shift = 24U; // EDP at bit 25, DP at bit 24
constexpr std::uint32_t pdu_format_shift = 16U;
constexpr std::uint32_t pdu_specific_shift = 8U;

/// Position of page bits inside the assembled PGN: EDP becomes bit 17, DP becomes bit 16.
constexpr std::uint32_t pgn_page_shift = 16U;

/// Starting at this PDU Format value, the frame is broadcast (PDU2).
constexpr std::uint32_t pdu2_threshold = 240U;

constexpr std::uint8_t not_available_marker = 0xFFU;
constexpr std::uint8_t sensor_error_marker = 0xFEU;

// Supported PGNs. The selection is deliberately small and practical: these are the groups an
// operator actually monitors in the field, all broadcast (PDU2) and all with byte-aligned
// SPNs, avoiding bit-level extraction before a concrete use case demands it.

/// Electronic Engine Controller 1 -- 50 ms, the most frequent group on the bus.
constexpr std::array<SpnField, 2> eec1_fields{{
    {.spn = domain::Spn{513U},
     .byte_offset = 2,
     .byte_length = 1,
     .name = "actual_engine_percent_torque"},
    {.spn = domain::Spn{190U}, .byte_offset = 3, .byte_length = 2, .name = "engine_speed"},
}};

/// Engine Temperature 1 -- 1 s.
constexpr std::array<SpnField, 2> et1_fields{{
    {.spn = domain::Spn{110U},
     .byte_offset = 0,
     .byte_length = 1,
     .name = "engine_coolant_temperature"},
    {.spn = domain::Spn{174U}, .byte_offset = 1, .byte_length = 1, .name = "fuel_temperature"},
}};

/// Engine Fluid Level/Pressure 1 -- 500 ms.
constexpr std::array<SpnField, 2> efl_p1_fields{{
    {.spn = domain::Spn{98U}, .byte_offset = 2, .byte_length = 1, .name = "engine_oil_level"},
    {.spn = domain::Spn{100U}, .byte_offset = 3, .byte_length = 1, .name = "engine_oil_pressure"},
}};

/// Fuel Economy (Liquid) -- 100 ms.
constexpr std::array<SpnField, 1> lfe_fields{{
    {.spn = domain::Spn{183U}, .byte_offset = 0, .byte_length = 2, .name = "engine_fuel_rate"},
}};

/// Dash Display -- 1 s.
constexpr std::array<SpnField, 1> dash_display_fields{{
    {.spn = domain::Spn{96U}, .byte_offset = 1, .byte_length = 1, .name = "fuel_level"},
}};

constexpr std::array<PgnDefinition, 5> pgn_definitions{{
    {.parameter_group_number = 61444U, .name = "EEC1", .fields = eec1_fields},
    {.parameter_group_number = 65262U, .name = "ET1", .fields = et1_fields},
    {.parameter_group_number = 65263U, .name = "EFL_P1", .fields = efl_p1_fields},
    {.parameter_group_number = 65266U, .name = "LFE", .fields = lfe_fields},
    {.parameter_group_number = 65276U, .name = "DD", .fields = dash_display_fields},
}};

} // namespace

auto decode_header(std::uint32_t identifier) noexcept -> J1939Header {
  const std::uint32_t bits = identifier & identifier_mask;

  const auto pdu_format = static_cast<std::uint8_t>((bits >> pdu_format_shift) & 0xFFU);
  const auto pdu_specific = static_cast<std::uint8_t>((bits >> pdu_specific_shift) & 0xFFU);

  // Page bits (EDP and DP) enter the PGN verbatim; they allow J1939 to address more
  // parameter groups than the format byte alone could represent.
  const std::uint32_t page_bits = ((bits >> page_bits_shift) & 0x03U) << pgn_page_shift;

  J1939Header header;
  header.priority = static_cast<std::uint8_t>((bits >> priority_shift) & 0x07U);
  header.source_address = static_cast<std::uint8_t>(bits & 0xFFU);

  if (pdu_format < pdu2_threshold) {
    header.parameter_group_number = page_bits | (static_cast<std::uint32_t>(pdu_format) << 8U);
    header.destination_address = pdu_specific;
  } else {
    header.parameter_group_number = page_bits | (static_cast<std::uint32_t>(pdu_format) << 8U) |
                                    static_cast<std::uint32_t>(pdu_specific);
  }

  return header;
}

auto find_pgn_definition(std::uint32_t parameter_group_number) noexcept
    -> std::optional<PgnDefinition> {
  for (const auto& definition : pgn_definitions) {
    if (definition.parameter_group_number == parameter_group_number) {
      return definition;
    }
  }

  return std::nullopt;
}

auto supported_pgns() noexcept -> std::span<const PgnDefinition> {
  return pgn_definitions;
}

auto read_field(std::span<const std::uint8_t> data, const SpnField& field) noexcept
    -> std::optional<std::uint64_t> {
  if (field.byte_length == 0 || field.byte_offset + field.byte_length > data.size()) {
    return std::nullopt;
  }

  const std::uint8_t most_significant = data[field.byte_offset + field.byte_length - 1];

  if (most_significant == not_available_marker || most_significant == sensor_error_marker) {
    return std::nullopt;
  }

  std::uint64_t value = 0;

  // Little-endian: the lowest-addressed byte is least significant. Swapping byte order here
  // goes unnoticed at small values (low RPM still looks plausible) and only surfaces as an
  // absurd reading once the machine accelerates.
  for (std::size_t index = field.byte_length; index > 0; --index) {
    value = (value << 8U) | data[field.byte_offset + index - 1];
  }

  return value;
}

auto decode_frame(const CanFrame& frame) -> std::vector<DecodedSignal> {
  const auto header = decode_header(frame.identifier);
  const auto definition = find_pgn_definition(header.parameter_group_number);

  if (!definition.has_value()) {
    return {};
  }

  const std::span<const std::uint8_t> data{frame.data.data(),
                                           std::min(frame.length, frame.data.size())};

  std::vector<DecodedSignal> signals;
  signals.reserve(definition->fields.size());

  for (const auto& field : definition->fields) {
    const auto raw_value = read_field(data, field);

    if (raw_value.has_value()) {
      signals.push_back(DecodedSignal{
          .spn = field.spn, .raw_value = *raw_value, .source_address = header.source_address});
    }
  }

  return signals;
}

} // namespace dauercollect::acquisition
