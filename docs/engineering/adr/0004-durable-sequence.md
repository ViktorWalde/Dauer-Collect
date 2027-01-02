# ADR-0004 -- Sequence Assigned at Acceptance, Durable Watermark

Status: **Proposed**. Motivated by D-01 (confirmed in execution).

## Context

In V1.0, sequence numbers were assigned during acquisition and restored at startup from
pending journal readings. Once the queue drained empty there was nothing left to restore, so
the sequence restarted at 1: a consumer deduplicating by sequence discarded all subsequent
data.

## Decision

- Sequence numbers are assigned by `dc-store`, at acceptance, per equipment.
- The watermark is dedicated durable state written into the cursor alongside commits, and is
  **never** derived from log contents (which segment deletion removes).
- On startup: `watermark = max(cursor.watermark, highest sequence in tail segment)`.

## Alternatives

| Alternative | Why not |
|---|---|
| Keep the last published line in the journal after compaction | Patches V1.0, but the rule still depends on log contents; suitable as a targeted M1 fix, not as long-term design |
| Derive sequence from wall clock | Target clock is untrusted (D-08) |
| Sequence as `(boot_id, counter)` | Changes the consumer contract; may join contract v2, but does not replace monotonicity |

## Consequences

- Acquisition stops numbering readings; it numbers batches (`batch_id`) for acceptance
  deduplication.
- Targeted fix applied to V1.0 in M1 (ahead of `dc-store` in M3): `JournalReadingQueue`
  persists per-equipment watermarks in `S <crc> <fleet> <equipment> <seq>` lines during
  compaction, and `restore_sequences` restores them even when the queue is empty, covered by
  regression tests in `tests/queue_tests.cpp`, `tests/crash_safety_tests.cpp`, and
  `fuzz/journal_replay_fuzz.cpp`.

## Verification

Test: drain, restart, collect -> sequence continues monotonically. Crash test at every point
of cursor persistence. Log fuzz property: no sequence repeats across reopens.
