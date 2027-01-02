# ADR-0006 -- Observation Time Model

Status: **Proposed**. Motivated by D-08.

## Context

The target has no RTC. Until NTP synchronizes, the wall clock is wrong; afterward, it steps.
V1.0 records `system_clock::now()` as though it were trustworthy. Moreover, internal timers
(keep-alive, backoff) must be immune to clock steps.

## Decision

Every observation carries four time fields:

| Field | Source | Purpose |
|---|---|---|
| `mono_ns` | kernel reception timestamp (`SO_TIMESTAMPING`) or `CLOCK_MONOTONIC` | reliable ordering and intervals within a boot |
| `boot_id` | `/proc/sys/kernel/random/boot_id` | makes `mono_ns` comparable across boots |
| `wall_ns` | `CLOCK_REALTIME` sampled at the same instant | wall-clock timestamp when trustworthy |
| `clock_quality` | kernel sync state (`adjtimex`) + step detection | tells the consumer whether `wall_ns` can be trusted |

Every internal deadline uses `CLOCK_MONOTONIC`. Wall-clock time never drives any decision
inside the collector; it is data, not control.

## Consequences

- The consumer can reconstruct accurate wall-clock timestamps for observations recorded prior
  to NTP sync using `(boot_id, mono_ns)` and the first synchronized sample from the same boot.
- MQTT contract v2 carries all four fields; v1 continues sending only `timestamp`.
- Also eliminates the D-06 defect class: the domain represents timestamps using a type with an
  explicit range rather than nanosecond `system_clock`.

## Verification

Tests with a fake clock: unsynchronized boot, synchronization with forward and backward steps,
and stalled clock. No test uses the real wall clock.
