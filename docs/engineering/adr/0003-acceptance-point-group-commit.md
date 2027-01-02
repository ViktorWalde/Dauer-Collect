# ADR-0003 -- Acceptance Point at Group Commit

Status: **Proposed**.

## Context

V1.0 calls `fsync` per observation on `push` and again on `ack`. With 2 to 50 ms `fsync`
latency on microSD, this caps throughput at a few dozen observations/s -- below a single ECU's
rate (D-02) -- and wears out the card.

## Decision

An observation is **accepted** when the group commit containing it completes `fdatasync`. A
group closes after 250 ms or 64 KiB, whichever comes first [provisional, RNF-90].

Before acceptance, an observation may be lost on a power cut; that window is **explicitly
declared** (RNF-02) and bounded by the group size plus the acquisition buffer.

## Alternatives

| Alternative | Why not |
|---|---|
| Per-observation `fsync` (V1.0) | Throughput falls below ingress rate on target |
| No `fsync` (trust page cache) | Loss window becomes "up to 30 s or more" with no controlled bound |
| `O_DSYNC` per write | Same cost as per-observation `fsync` |

## Consequences

- V1.0 invariant 1 ("an accepted reading is never lost") continues to hold, with acceptance
  redefined. What changes is honest and explicit: there is an up-to-250 ms window before
  acceptance, which previously was zero **at the cost of continuous silent drops (D-03)**.
- `Accepted` is published only after `fdatasync`; acquisition retains the batch until then.

## Verification

Crash test cutting execution at every phase of commit; commit latency measured under load;
accounting invariant "received = accepted + dropped" (RF-10).
