#pragma once

/// Responsibility: Compute IEEE 802.3 CRC-32 checksums over arbitrary byte sequences to detect
/// torn or corrupted on-disk journal records.
/// Role: specialist
/// Orchestrated by: queue/journal_format
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Durable Queue

#include <cstdint>
#include <string_view>

namespace dauercollect::platform {

/// CRC-32 (IEEE 802.3, reflected, polynomial 0xEDB88320) over arbitrary bytes.
///
/// Used by the durable queue to distinguish a line written by this process from a line
/// returned differently by storage. This is not a cryptographic hash and does not defend
/// against deliberate tampering; it handles the real-world field case of an SD card or eMMC
/// returning a partially written sector after power loss.
[[nodiscard]] auto crc32(std::string_view data) noexcept -> std::uint32_t;

} // namespace dauercollect::platform
