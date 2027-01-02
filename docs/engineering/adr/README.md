# Architecture Decision Records (ADR)

One file per structural decision: context, decision, rejected alternatives, consequences, and
how the decision is verified. An accepted ADR is never edited to reverse course: a new ADR
**supersedes** it, and the old one is marked "Superseded by ADR-nnnn."

Statuses: `Proposed` (awaiting owner), `Accepted`, `Superseded`, `Rejected`.

| ADR | Decision | Status |
|---|---|---|
| [0001](0001-dds-internal-bus.md) | DDS as host-local internal event bus | Accepted (direction); implementation contingent on spike |
| [0002](0002-data-and-control-plane.md) | Long-term data in segmented log; DDS only for control and short-haul transfer | Proposed |
| [0003](0003-acceptance-point-group-commit.md) | Acceptance point at group commit, with declared loss window | Proposed |
| [0004](0004-durable-sequence.md) | Sequence assigned at acceptance, durable watermark | Proposed |
| [0005](0005-log-retention-cap.md) | Log retention cap policy | Proposed -- **owner decision pending** |
| [0006](0006-time-model.md) | Monotonic + wall clock + clock quality on every observation | Proposed |
| [0007](0007-renode-system-emulation.md) | Renode for full-system aarch64 emulation in nightly CI | Proposed -- spike pending |
