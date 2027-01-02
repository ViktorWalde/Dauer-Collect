# Engineering -- Continuing DauerCollect Beyond V1.0

Engineering phase that precedes any new code. It starts from a diagnostic baseline of what
exists today and arrives at requirements, a failure model, target architecture,
verification/CI, environment setup, repository layout, and separation of responsibilities.

Core premise running through every document: **continuous failure and pressure are the normal
operating state.** The happy path is a special case.

## Reading order

| # | Document | Question it answers |
|---|---|---|
| 01 | [Diagnostics](01-diagnostics.md) | What exists, what works well, and what fails -- with evidence |
| 02 | [Requirements](02-requirements.md) | What the system must do (RF) and with what measurable quality (RNF) |
| 03 | [Failure Model](03-failure-model.md) | Each failure mode: detection, response, requirement, and test |
| 04 | [Target Architecture](04-architecture.md) | How the system is structured to meet 02 under 03; DDS as internal bus |
| -- | [ADRs](adr/README.md) | Structural decisions, with alternatives and consequences |
| 05 | [Verification and CI](05-verification-and-ci.md) | How each requirement is proven; local CI and GitHub Actions |
| 06 | [Environment](06-environment.md) | VS Code, toolchain, tools -- local and reproducible |
| 07 | [Directory Structure](07-directory-structure.md) | Where everything lives, and the dependency rule between directories |
| 08 | [Responsibilities](08-responsibilities.md) | How code is split by responsibility, and which mechanism enforces each rule |

## Status

**M0 delivered and M1 implemented on V1.0** (unified CI, fuzz targets in CTest, fixes for
`D-01`, `D-06`, `D-07`, `D-09`, `D-14`, and `N-01`..`N-09`, responsibility decomposition and
automated architecture-map verification, plus the continuous delivery CD pipeline). The
structural increments M2..M6 remain proposed for owner review.

Execution order ([04](04-architecture.md), section 10): **M0** (delivered) -> **M1**
(implemented) -> M2 (measure) -> M3 (segmented log) -> M4 (in-process bus) -> M5 (DDS,
multi-process) -> M6 (time model, TLS, metrics).

## Pending owner decisions

| Decision | Where |
|---|---|
| Approve requirements and `[provisional]` values as starting point | [02](02-requirements.md) |
| Log retention cap policy | [ADR-0005](adr/0005-log-retention-cap.md) |
| Confirm Cyclone DDS as primary spike candidate | [ADR-0001](adr/0001-dds-internal-bus.md) |
| Project license (affects DDS dependency) | [ADR-0001](adr/0001-dds-internal-bus.md) |
| Evolution of the V1.0 sequence watermark (M1) into the `dc-store` cursor (M3) | [01](01-diagnostics.md), [ADR-0004](adr/0004-durable-sequence.md) |
| Remaining adoption cadence for target-per-layer CMake split and `InMemoryReadingQueue` | [08](08-responsibilities.md), section 7 |
