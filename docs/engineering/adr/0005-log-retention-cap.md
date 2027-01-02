# ADR-0005 -- Log Retention Cap Policy

Status: **Proposed -- owner decision pending.** This ADR lays out the options and a
recommendation; it does not decide unilaterally, because every option discards data in some
way.

## Context

Without a cap, an extended network outage fills the disk and crashes the collector (D-04,
D-12). Any cap forces a choice of what to discard. V1.0 deferred the decision for lack of
measurements (how fast the log grows per hour, how much disk remains on target); increment M2
produces those numbers.

## Options

| Option | Loses | Gains | Risk |
|---|---|---|---|
| A. Drop the **oldest** segment | oldest data | collection never stops; recent data (most operationally useful) is preserved | historical gap at the start of the outage |
| B. **Reject** new data | newest data | everything already accepted remains intact | collector goes "blind" during the worst phase of the outage |
| C. **Age**-based cap | data older than X | simple rule to explain | depends on consumer requirements, which do not yet exist |
| D. **Decimate** old data (keep 1 of every N per SPN) | temporal resolution of old data | full timeline preserved at lower resolution | complexity; mutates already-accepted data |

## Recommendation

**Option A**, paired with: a `GAP` record in the log covering the dropped sequence range, a
declared gap in the MQTT contract, counters and transition logs, and a warning before the cap
is hit (for instance at 80 %). Option D can evolve on top of A once a consumer exists to weigh
in.

## Pending from owner

1. Choose the policy.
2. Define the default cap (bytes or fraction of free disk) after M2 measurements.
