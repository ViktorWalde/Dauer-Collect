// Target: J1939 decoding (`decode_header`, `decode_frame`).
//
// The CAN bus is untrusted input: any node can transmit any identifier and any length.
// Properties:
//   1. header fields stay within their bit widths (3-bit priority, 18-bit PGN);
//   2. PDU1 (PF < 240) carries a destination and zeros the low PGN byte; PDU2 has no
//      destination and includes PDU Specific as the low PGN byte;
//   3. every decoded signal belongs to the frame's PGN definition, appears at most once,
//      fits within its field width, and is never a 0xFF/0xFE sentinel;
//   4. fields extending past the frame's declared length never yield signals.

#include "dauercollect/acquisition/j1939.hpp"
#include "support/fuzz_input.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>

using dauercollect::acquisition::CanFrame;
using dauercollect::fuzzing::FuzzInput;
using dauercollect::fuzzing::require;

namespace {

constexpr std::uint32_t pdu2_threshold = 240U;

auto check_header(std::uint32_t identifier) -> void {
  const auto header = dauercollect::acquisition::decode_header(identifier);
  const auto bits = identifier & 0x1FFFFFFFU;
  const auto pdu_format = (bits >> 16U) & 0xFFU;
  const auto pdu_specific = (bits >> 8U) & 0xFFU;

  require(header.priority <= 7U, "priority is 3 bits");
  require(header.parameter_group_number <= 0x3FFFFU, "PGN is 18 bits");
  require(header.source_address == (bits & 0xFFU), "source address is the low byte");

  if (pdu_format < pdu2_threshold) {
    require(header.destination_address.has_value() && *header.destination_address == pdu_specific,
            "PDU1 carries destination in PDU Specific");
    require((header.parameter_group_number & 0xFFU) == 0U,
            "PDU1 PGN must not include destination byte");
  } else {
    require(!header.destination_address.has_value(), "PDU2 is broadcast with no destination");
    require((header.parameter_group_number & 0xFFU) == pdu_specific,
            "PDU2 PGN must include PDU Specific");
  }
}

} // namespace

// NOLINTNEXTLINE(readability-identifier-naming): required by the libFuzzer entry-point ABI.
extern "C" auto LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) -> int {
  FuzzInput input{std::span{data, size}};

  CanFrame frame;
  frame.identifier = input.take_integral<std::uint32_t>();
  frame.length = input.take_integral<std::uint8_t>(); // intentionally > 8 at times

  const auto payload = input.take_bytes(frame.data.size());
  std::ranges::copy(payload, frame.data.begin());

  check_header(frame.identifier);

  const auto header = dauercollect::acquisition::decode_header(frame.identifier);
  const auto definition =
      dauercollect::acquisition::find_pgn_definition(header.parameter_group_number);
  const auto signals = dauercollect::acquisition::decode_frame(frame);

  if (!definition.has_value()) {
    require(signals.empty(), "unknown PGN must produce no signals");
    return 0;
  }

  const auto visible_length = std::min(frame.length, frame.data.size());
  std::set<std::uint32_t> seen;

  for (const auto& signal : signals) {
    const auto field = std::ranges::find_if(
        definition->fields, [&](const auto& candidate) { return candidate.spn == signal.spn; });

    require(field != definition->fields.end(), "signal must belong to the frame's PGN");
    require(seen.insert(signal.spn.value()).second, "each SPN appears at most once");
    require(field->byte_offset + field->byte_length <= visible_length,
            "field extending beyond frame length must not yield a signal");

    const auto bits = 8U * field->byte_length;
    require(bits >= 64U || signal.raw_value < (std::uint64_t{1} << bits),
            "raw value must fit within field width");

    const auto most_significant = signal.raw_value >> (bits - 8U);
    require(most_significant != 0xFFU && most_significant != 0xFEU,
            "unavailable and sensor-error markers must never become readings");
  }

  return 0;
}
