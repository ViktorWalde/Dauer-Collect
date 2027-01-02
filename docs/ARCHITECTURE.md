# Architecture

DauerCollect is structured to keep business rules isolated from unstable boundaries:
hardware, filesystem, network, and the operating system.

To walk through the project linearly -- which file acts at each step, which variable holds
the data, and who calls whom -- see [MAP.md](MAP.md). For the auto-generated file-by-file
responsibility inventory and Mermaid dependency graphs, see
[ARCHITECTURE_MAP.md](ARCHITECTURE_MAP.md). For the formal architecture notes and
responsibility catalog, see [engineering/04-architecture.md](engineering/04-architecture.md)
and [engineering/08-responsibilities.md](engineering/08-responsibilities.md).

The domain knows how to represent a reading. It does not know how to open a CAN interface,
write to disk, publish over MQTT, or run as a daemon. Those concerns enter through small
ports and adapters.

## Overview

```mermaid
flowchart LR
  Machine[CAN/J1939 Machine] --> Source[SocketCanReadingSource]
  Sim[SimulatedReadingSource] --> SourcePort[ReadingSource]
  Source --> SourcePort
  SourcePort --> App[Collector]
  App --> QueuePort[ReadingQueue]
  QueuePort --> Store[(JournalReadingQueue)]
  App --> PubPort[ReadingPublisher]
  PubPort --> Mqtt[MqttReadingPublisher]
  Mqtt --> Broker[MQTT broker]
```

## Layers

### Domain

Current types:

- `Equipment`: identifies a fleet/farm and an equipment unit.
- `Spn`: identifies a J1939 Suspect Parameter Number.
- `Reading`: immutable reading containing equipment, SPN, raw value, acquisition timestamp
  (normalized to milliseconds via `floor<milliseconds>` so RAM and disk representations
  match exactly, `D-14`), and sequence number.
- `Timestamp`: acquisition instant, with allocation-free, `std::locale`-independent ISO 8601
  UTC formatting and parsing (`N-05`).
- `SequenceGenerator`: monotonic per-equipment sequence counter that throws
  `std::overflow_error` upon reaching `UINT64_MAX` instead of wrapping to zero (`N-07`).

Domain rules:

- does not depend on Linux, MQTT, files, threads, or JSON;
- raw values never receive scaling or offsets;
- timestamps are never recomputed after acquisition;
- identities allow only `[A-Za-z0-9._-]`, because of MQTT topics and JSON serialization.

Restricting the alphabet in `Equipment` solves three problems at once: `/` would break the
topic hierarchy, `+` and `#` would turn a publish into a subscription wildcard, and quotes
or control characters would require escaping in every layer that touches the name.
Validating at the domain boundary eliminates repeated escaping in higher layers.

### Application

`Collector` coordinates the pipeline without knowing any concrete adapter:

- receives readings from `ReadingSource`;
- persists them into `ReadingQueue`;
- publishes them via `ReadingPublisher`;
- acknowledges the queue only after publication is confirmed.

`Config` parses the command line, accumulates all validation errors at once (including
cross-field rules such as `--password` without `--username`, port zero, empty paths, CAN
interface names longer than `IFNAMSIZ - 1`, and invalid equipment identity, `N-09`), and
returns an error result rather than throwing: bad CLI flags are user errors, and the
useful response is a message, not `std::terminate`.

### Adapters and Specialist/Orchestrator Decomposition

Adapters live at the edges and follow an explicit **orchestrator + private specialists**
structure so each translation unit has one focused responsibility (verified by
`ci/checks/architecture_graph.py` and documented in
[ARCHITECTURE_MAP.md](ARCHITECTURE_MAP.md)):

- **Acquisition (`acquisition/`):**
  - `SocketCanReadingSource` (orchestrator) -- coordinates non-blocking acquisition,
    decoded/ignored batch budgets (`N-03`), optional `source_address_filter`, and sequence
    assignment;
  - `src/acquisition/socketcan_io.hpp/.cpp` (private specialist) -- encapsulates Linux
    SocketCAN kernel plumbing (`AF_CAN`/`CAN_RAW`, `CAN_RAW_FILTER`, `SO_TIMESTAMPNS`,
    `recvmsg()` + `SCM_TIMESTAMPNS` frame extraction, `N-02`/`N-03`/`N-09`);
  - `j1939.hpp/.cpp` (public pure specialist) -- stateless 29-bit CAN ID to PGN and SPN
    field decoding;
  - `SimulatedReadingSource` -- fixed deterministic frames for tests and hardware-free
    demos.
- **Durable queue (`queue/`):**
  - `JournalReadingQueue` (orchestrator) -- manages the in-memory `pending_` queue,
    per-equipment `last_sequences_` watermark map (`D-01`), replay loop, and compaction
    policy;
  - `src/queue/journal_format.hpp/.cpp` (private specialist) -- encodes and decodes `P`,
    `A`, and `S` lines with CRC-32 framing and the 8192-byte line-length bound (`N-06`);
  - `src/queue/journal_file.hpp/.cpp` (private specialist) -- provides low-level POSIX
    durability primitives: exclusive `.lock` sidecar via `flock(LOCK_EX | LOCK_NB)`
    (`D-09`), complete `write_all` with `EINTR` retry, file/directory `fsync`, tail
    truncation, and exception-safe atomic replacement (`atomic_replace_journal`).
- **MQTT uplink (`uplink/`):**
  - `MqttReadingPublisher` (orchestrator) -- owns MQTT 3.1.1 QoS 1 session state,
    lazy connect/reconnect, packet identifiers, bounded `disconnect()` (`N-09`), and
    `PINGREQ` keep-alive;
  - `mqtt_codec.hpp/.cpp` (public pure specialist) -- byte-level MQTT 3.1.1 packet
    encoding and decoding with strict fixed-header flag validation (`N-09`);
  - `src/uplink/tcp_transport.hpp/.cpp` (private specialist) -- bounded non-blocking POSIX
    TCP connection (`getaddrinfo` with numeric-IP fast path, per-candidate deadline budget
    sharing `N-04`, monotonic `poll` deadlines) and bounded stream I/O with a 16-byte
    incoming packet cap (`N-01`);
  - `src/uplink/reconnect_backoff.hpp/.cpp` (private specialist) -- exponential reconnect
    backoff with deterministic xorshift64 jitter (`N-08`).
- **Platform (`platform/`):**
  - journald-formatted stderr logging (`logging.hpp/.cpp`), async-signal-safe shutdown
    handling (`signal_handling.hpp/.cpp`), compile-time CRC-32 (`crc32.hpp/.cpp`), strict
    integer/hex scanning (`number_scanning.hpp/.cpp`), and shared POSIX errno helpers
    (`posix_error.hpp`: `is_would_block`, `format_posix_error`).

## Expected Flow

```mermaid
sequenceDiagram
  participant Source as ReadingSource
  participant App as Collector
  participant Queue as ReadingQueue
  participant Pub as ReadingPublisher
  participant Broker as MQTT broker

  Source->>App: Reading
  App->>Queue: push(reading)
  Note over Queue: write + fsync before accepting
  App->>Queue: peek()
  Queue-->>App: pending Reading
  App->>Pub: publish(reading)
  Pub->>Broker: PUBLISH QoS 1
  Broker-->>Pub: PUBACK
  Pub-->>App: success
  App->>Queue: ack(reading)
```

A publish failure **stops** draining for the current cycle instead of skipping ahead to
the next reading. Continuing forward would deliver readings out of order and, when the
broker is offline, burn a network timeout on every reading in the queue on every cycle.
Stopping on the first failure preserves per-equipment ordering and turns network outages
into a growing queue.

## J1939 Decoding

The 29-bit CAN identifier is laid out as follows:

```text
 28..26   25    24    23..16    15..8     7..0
priority  EDP   DP   PDU Format PDU Spec  Source Address
```

The PGN is assembled as `(EDP << 17) | (DP << 16) | (PF << 8) | PS`, with one exception
that trips up hasty readers of the specification: when `PF < 240`, the frame is
peer-to-peer (PDU1) and the `PS` byte is the **destination address**, not part of the PGN.
Including the destination address in the PGN would make every pair of nodes look like a
different parameter group, and no lookup table would match.

PGNs supported in V1.0, all broadcast (PDU2) with byte-aligned SPNs:

| PGN | Name | Extracted SPNs |
|---|---|---|
| 61444 | EEC1 | 513 (actual engine torque), 190 (engine speed, 2 bytes) |
| 65262 | ET1 | 110 (coolant temperature), 174 (fuel temperature) |
| 65263 | EFL/P1 | 98 (engine oil level), 100 (engine oil pressure) |
| 65266 | LFE | 183 (fuel rate, 2 bytes) |
| 65276 | DD | 96 (fuel level) |

Multibyte fields are read in little-endian order. A most significant byte equal to `0xFF`
means "parameter not available" and `0xFE` means "sensor error"; in both cases the field
is discarded rather than emitted as a measurement. Publishing those sentinel codes would
report 255 degrees whenever a sensor is absent.

## Durable Queue

Append-only text file, one line per operation:

```text
P <8-hex-digit crc32> <JSON record>
A
S <8-hex-digit crc32> <fleet> <equipment> <last sequence>
```

`P` enqueues a reading; `A` confirms that the oldest pending reading was delivered; `S`
persists the highest sequence watermark per equipment during compaction (even when the
queue becomes empty, `D-01`), guaranteeing that sequence numbering never moves backward
after a restart (Invariant 5). The acknowledgement marker does not carry which reading was
acknowledged because it does not need to: the port contract only permits acknowledging the
reading returned by `peek()`, which is always the head of the queue.

Six decisions uphold the durability guarantee:

1. **Append-only.** Always writing at the end (`O_APPEND`) turns "update the queue" into a
   single sequential write. An in-place structure would need atomic multi-sector writes to
   avoid corruption on a crash; an append can only end up complete or truncated, and
   truncation is detectable by the missing newline.
2. **Per-record and per-watermark CRC.** A complete write is not the same as an intact
   write: SD cards and eMMC storage can return half-written sectors after power loss.
   Without a CRC, a corrupted line that still happened to be valid JSON would silently turn
   into a bogus reading.
3. **Truncating recovery with a line-length bound (`N-06`).** On open, replay enforces an
   8192-byte cap per line (preventing OOM on garbage without newlines), stops at the first
   invalid line, truncates the file there, and calls `fsync` when `sync_on_write` is
   enabled. Without truncation, the next append would land after a broken line and every
   future open would stop at the same offset, discarding everything written after the
   crash.
4. **Atomic, exception-safe compaction.** Once accumulated acknowledgements cross the
   compaction threshold, the file is rewritten with pending readings and `S` watermarks
   into a temporary file, `fsync`ed (respecting `sync_on_write`) before `rename`, followed
   by `fsync` of the parent directory, opening the new file descriptor *before* closing
   the old one (`atomic_replace_journal`). Either the new file appears whole, or the old
   one remains valid.
5. **Directory `fsync` on open.** An `O_CREAT` leaves the new directory entry in the
   filesystem cache, not on stable storage. Without syncing the parent directory, power
   loss right after the first `push` could lose the journal filename itself, losing
   readings already confirmed as durable even though the file contents were flushed. The
   cost is one `fsync` per open, not per record.
6. **Exclusive sidecar lock (`.lock`, `D-09`).** On open, `JournalReadingQueue` acquires
   `flock(LOCK_EX | LOCK_NB)` on `<journal>.lock`, which survives `compact()` / `rename()`
   and is released automatically by the kernel even on `SIGKILL`. A second instance
   pointing at the same journal is rejected immediately, preventing silent line
   interleaving.

Accepted consequence: persisting `push` and persisting `ack` are separate points in time,
so a crash between publish and `ack` replays the reading. That is the at-least-once
delivery contract -- duplicates are resolved by sequence number at the consumer, whereas
silent loss has no recovery.

### Known Limitation: The Queue Is Unbounded

Compaction removes applied `ack` markers, not pending readings. Nothing in the code limits
journal size, record age, or queue depth: while the broker is unreachable, the file grows
as long as disk space remains.

The failure mode is concrete. On an SD card in field equipment, days of an unreachable
broker fill the card; the `write` inside the next `push` fails, `JournalReadingQueue`
throws `std::runtime_error` -- rightly so, because there is no usable durable queue
without a writable file -- and the process exits. systemd restarts it, open fails again,
and the collector enters a restart loop. In other words, the mechanism built to survive a
prolonged network outage is what fails during a prolonged network outage.

V1.0 leaves this unaddressed deliberately: any bound forces a policy choice on **what to
drop**, and that choice conflicts with Invariant 1 (accepted readings must not disappear)
in a way that must be designed explicitly rather than improvised. Plausible options, all
with trade-offs:

- **Size cap, dropping the oldest entries.** Preserves recent data, which is usually the
  most actionable, but changes "nothing confirmed is lost" into "nothing is lost up to the
  cap" -- and that must be logged and documented explicitly, never silent;
- **Size cap, rejecting new readings.** Keeps everything already accepted intact at the
  cost of stopping collection; honest, and likely worse in the field;
- **Age cap.** Telemetry from weeks ago is rarely worth its disk space, but the right
  cutoff depends on the downstream consumer, which does not exist yet.

Before choosing, we need measurements: how fast the journal grows per hour of real
collection, and how much spare disk typical hardware has. Without those two numbers, any
cap would be a guess dressed up as a decision.

## MQTT Contract

Topic:

```text
dauer/{fleet}/{equipment}
```

Payload:

```json
{
  "spn": 190,
  "raw_value": 12000,
  "timestamp": "2026-07-07T12:34:56.789Z",
  "sequence": 42
}
```

Identity lives only in the topic, never in the body: repeating it would create two sources
of truth that can diverge. QoS 1 is the only level coherent with the rest of the design --
QoS 0 confirms nothing, leaving queue `ack` with no basis; QoS 2 would add two network
round-trips to eliminate duplicates that sequence numbers already handle. `RETAIN` is off:
in telemetry, retained messages turn stale data into something served as current.

### Keep-Alive

CONNECT advertises a keep-alive interval to the broker (default 60 s), and section
3.1.2.10 of the MQTT 3.1.1 specification requires the *client* to send a PINGREQ within
that interval: after 1.5x the interval with no traffic, the broker drops the connection on
its own.

A collector whose only traffic is published readings hits that exact condition whenever
the bus goes quiet -- engine off, ignition off. When the machine starts up again, the
connection would already be dead, triggering a reconnect and an "uplink unavailable"
warning that describes no real fault.

Therefore the main loop calls `keep_alive()` during idle cycles, and the publisher sends
`PINGREQ` at **half** the advertised interval (computed in milliseconds, `N-09`): the ping
must arrive before the broker gives up, and the margin covers network latency and a
delayed cycle. The response is validated with `is_pingresp` rather than blindly consumed --
a broker sending an unexpected packet would leave orphan bytes in the stream and misalign
the next PUBACK.

`keep_alive()` never opens a connection: with nothing to publish, keeping a socket alive
when no reading is waiting only wastes network traffic. `publish` is what connects.

## Invariants

1. An accepted reading must never disappear silently.
2. The durable queue is the source of truth for what remains to be published.
3. Queue `ack` happens only after publication is confirmed.
4. An offline broker grows the queue and does not crash the process.
5. Per-equipment sequence numbers never move backward, even across restarts.
6. Builds and tests must run cleanly from the terminal.

Invariant 5 relies on two coordinated mechanisms: `JournalReadingQueue` persists the
highest sequence watermark per equipment (`S` lines, `D-01`) during compaction even when
the queue drains to empty, and `restore_sequences` feeds `queue.last_sequences()` into
`SequenceGenerator` before any new reading is accepted. Without that, a process restarted
with an empty queue would emit sequence 1 again, and the consumer would discard fresh data
as duplicates -- data loss caused by the very mechanism built to prevent it.

## Next Direction

With V1.0 complete, the highest-value order of work is:

1. **A journal cap**, backed by the field measurements needed to justify it (see the known
   limitation above). This comes first because it is the only gap that can bring down the
   collector in the field, not just an extra feature;
2. a Go MQTT consumer, exercising the contract from the receiving side and covering
   backend/distributed-systems concerns;
3. multiple equipments per process, with one queue per identity;
4. metrics and observability -- queue depth and journal size are the first two worth
   exposing, directly supporting (1);
5. DauerSim as a more realistic CAN/J1939 frame source.
