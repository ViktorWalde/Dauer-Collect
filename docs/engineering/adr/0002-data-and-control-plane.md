# ADR-0002 -- Long-Term Data in Segmented Log; DDS for Control and Short-Haul Transfer

Status: **Proposed**.

## Context

The uplink can be offline for days (F-27). Something must retain the backlog durably across
power cuts, without consuming RAM (D-04), and with cheap reclamation of delivered records
(D-05). DDS offers `TRANSIENT`/`PERSISTENT` durability and `KEEP_ALL` history.

## Decision

- The **segmented log** owned by `dc-store` is the sole store for accepted data.
- `dc-uplink` reads the log **directly, read-only**, starting from the durable cursor.
- DDS carries only short-haul observation batches from acquisition to acceptance, plus
  progress (`Accepted`, `Committed`, `Delivered`) and health events.

## Alternatives

| Alternative | Why not |
|---|---|
| DDS `KEEP_ALL` history as uplink queue | Keeps backlog in writer RAM -- directly reproduces D-04 |
| DDS `PERSISTENT` durability service | `fsync` guarantees and power-cut recovery depend on vendor internals and cannot be verified by project tests; our own log already has crash tests |
| SQLite as the log | Serious option; deferred for now because our access pattern is append + head reclamation, which a segmented log handles with sequential writes and O(1) deletion, and the project already masters the format. Revisit if non-sequential queries emerge |

## Consequences

- Two concurrent users of the same files (store writes, uplink reads): the format must support
  safe concurrent reading -- a record becomes visible to uplink only after `Committed`, which
  is published only after `fdatasync`.
- Uplink requires its own corrupted-log reader fuzz test.
- The binary segment format is versioned in the segment header; format changes require either
  a legacy reader or explicit migration (F-52).

## Verification

Segment reader fuzzing; enumerated crash tests (`SIGKILL` at every write point); 7-day backlog
soak test with constant RSS (RNF-14, RNF-20).
