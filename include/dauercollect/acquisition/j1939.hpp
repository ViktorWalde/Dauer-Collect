#pragma once

/// Responsibility: Decode 29-bit SAE J1939 CAN identifiers and extract raw little-endian SPN
/// values for supported broadcast PGNs while filtering unavailable and sensor-error markers.
/// Role: specialist
/// Orchestrated by: acquisition/socketcan_reading_source, acquisition/simulated_reading_source
/// Criticality: data, security [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Acquisition

#include "dauercollect/domain/spn.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace dauercollect::acquisition {

/// Raw CAN frame decoupled from the Linux kernel struct.
///
/// Copying into a dedicated type costs eight bytes and pays off immediately: the entire
/// decoder becomes testable without sockets, `vcan` interfaces, or privileges, and the only
/// code that knows `<linux/can.h>` stays in the adapter.
struct CanFrame final {
  /// 29-bit extended identifier (J1939 always uses extended frames).
  std::uint32_t identifier{0};

  std::array<std::uint8_t, 8> data{};

  /// Valid byte count in `data`; J1939 uses 8 for all PGNs supported here.
  std::size_t length{0};
};

/// Fields of a J1939 identifier in the order they appear across the 29 bits.
struct J1939Header final {
  /// 0 (highest urgency) to 7. Affects only bus arbitration, not data meaning.
  std::uint8_t priority{0};

  /// Parameter Group Number: identifies *which* group of parameters the frame carries.
  std::uint32_t parameter_group_number{0};

  /// Source Address of the transmitting node (engine, transmission, instrument cluster).
  std::uint8_t source_address{0};

  /// Destination address when the PGN is peer-to-peer (PDU1); empty for broadcast (PDU2).
  std::optional<std::uint8_t> destination_address;
};

/// A decoded signal: which parameter and the raw value read from the frame.
///
/// No scaling or unit conversion happens here by domain decision: `raw_value` is exactly
/// what the bus transmitted. Converting to RPM or degrees Celsius belongs to the consumer,
/// and doing so here would irreversibly lose information.
struct DecodedSignal final {
  domain::Spn spn{0U};
  std::uint64_t raw_value{0};

  /// Source Address of the node that transmitted the frame, preserved to distinguish
  /// multiple ECUs broadcasting the same PGN on the bus (N-09).
  std::uint8_t source_address{0};
};

/// Location of an SPN inside the eight payload bytes of a PGN.
struct SpnField final {
  domain::Spn spn{0U};

  /// Byte offset from the start of the payload (byte-aligned SPN).
  std::size_t byte_offset{0};

  /// Field width in bytes, decoded in little-endian order per SAE J1939.
  std::size_t byte_length{1};

  /// Short parameter name for logging and diagnostics.
  std::string_view name;
};

/// A supported PGN and the SPNs this project extracts from it.
struct PgnDefinition final {
  std::uint32_t parameter_group_number{0};
  std::string_view name;
  std::span<const SpnField> fields;
};

/// Splits the fields of a 29-bit J1939 identifier.
///
/// Subtlety from the specification: when PDU Format is less than 240, the frame is
/// peer-to-peer (PDU1) and the following byte is the *destination*, not part of the PGN;
/// at 240 and above, the frame is broadcast (PDU2) and that byte is part of the PGN.
/// Including the destination in the PGN would make every node pair look like a different
/// parameter group.
[[nodiscard]] auto decode_header(std::uint32_t identifier) noexcept -> J1939Header;

/// Returns the definition of a supported PGN, or empty if this project does not decode it.
[[nodiscard]] auto find_pgn_definition(std::uint32_t parameter_group_number) noexcept
    -> std::optional<PgnDefinition>;

/// Returns all PGNs supported by this project.
[[nodiscard]] auto supported_pgns() noexcept -> std::span<const PgnDefinition>;

/// Reads the raw little-endian value of a field.
///
/// Returns empty when the field does not fit in the payload or when the bus itself marked
/// the parameter as unavailable or in error. J1939 reserves the top of the range for this:
/// a most-significant byte of `0xFF` means "not available" and `0xFE` means "sensor error".
/// Publishing those sentinels as measurements would send 255-degree temperatures to the
/// broker whenever a sensor is absent.
[[nodiscard]] auto read_field(std::span<const std::uint8_t> data, const SpnField& field) noexcept
    -> std::optional<std::uint64_t>;

/// Decodes an entire CAN frame into the signals it carries.
///
/// Frames with an unsupported PGN return an empty list rather than an error: a real bus
/// carries dozens of groups this collector does not track, and treating each one as a
/// failure would flood logs with noise that nobody can act on.
[[nodiscard]] auto decode_frame(const CanFrame& frame) -> std::vector<DecodedSignal>;

} // namespace dauercollect::acquisition
