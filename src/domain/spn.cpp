/// Responsibility: Provide a strongly typed J1939 Suspect Parameter Number (SPN) wrapper to
/// prevent confusing parameter identifiers with raw values or sequence counts.
/// Role: specialist
/// Orchestrated by: domain/reading, acquisition, serialization
/// Criticality: data [provisional]
/// Documented in: docs/ARCHITECTURE.md, section Domain

#include "dauercollect/domain/spn.hpp"

namespace dauercollect::domain {

static_assert(Spn{190U}.value() == 190U);

} // namespace dauercollect::domain
