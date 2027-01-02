# 04 -- Target Architecture

Architecture for continuing DauerCollect beyond V1.0. It addresses the diagnostics
([01](01-diagnostics.md)), meets the requirements ([02](02-requirements.md)), and handles
every failure mode in [03](03-failure-model.md). Structural decisions live in the ADRs under
[`adr/`](adr/README.md).

Status: **proposed for review**. Increments M2..M6 are not yet implemented.

## 1. Principles

Derived from the failure model. Every decision below cites the principle that supports it.

| # | Principle | Concrete consequence |
|---|---|---|
| P1 | **Failure is state, not an exception.** | Each component owns an operating-mode state machine (Normal, Degraded-*, Overload, Shutting-Down), published on transitions. Environment errors never terminate a process. |
| P2 | **Every queue has a cap and every wait has a deadline.** | No structure grows without a configured limit; no call blocks without a monotonic deadline. |
| P3 | **Pressure propagates backward to a declared drop point.** | Explicit backpressure; the sole pre-acceptance drop point is the acquisition buffer, and it counts every drop. |
| P4 | **Whoever reads hardware waits for nobody.** | Acquisition isolated in its own process, with zero disk and zero network I/O. |
| P5 | **One explicit acceptance point.** | Data is "accepted" when storage's group commit syncs (ADR-0003). Before: bounded, counted loss. After: none, except the retention cap policy. |
| P6 | **Durable state has a single owner.** | Only storage writes the log, the delivery cursor, and the sequence watermark (ADR-0004). |
| P7 | **No silent loss.** | Every loss produces a counter + transition log + declared gap in the stream. |
| P8 | **Idempotent, monotonic operations between components.** | Control messages carry "up to here" (maximum), never "+1": duplicates and reordering cause no harm. |
| P9 | **Compartmentalized isolation (bulkhead).** | One process per unstable resource (CAN, disk, network); killing one never brings down the others. |
| P10 | **Testable determinism.** | Clock, bus, disk, and network enter through ports; tests use deterministic adapters (in-process bus, fake clock, fault-injected disk). |

## 2. Context (C4 level 1)

```mermaid
flowchart LR
    ECU["Machine ECUs<br/>(J1939)"] -- CAN --> DC["DauerCollect<br/>(edge gateway)"]
    Sim["DauerSim<br/>(bench, SIL)"] -. vcan .-> DC
    DC -- "MQTT 3.1.1 QoS 1 + TLS" --> Broker["MQTT Broker"]
    Broker --> Consumer["Consumer/backend"]
    Ops["Operator<br/>(journalctl, systemctl)"] --> DC
```

Nothing changes at the external boundaries: CAN enters, MQTT exits. What changes is the
interior.

## 3. Containers (C4 level 2)

Three processes, each owning one unstable resource, connected by a **host-local DDS bus**
(ADR-0001) and a **segmented on-disk log** (ADR-0002).

```mermaid
flowchart LR
    subgraph host["Linux Target (single host)"]
        direction LR
        ACQ["dc-acquire<br/>CAN -> observations<br/>no disk, no network"]
        STO["dc-store<br/>acceptance, sequence,<br/>segmented log"]
        UPL["dc-uplink<br/>MQTT/TLS,<br/>in-flight window"]
        LOG[("segmented log<br/>+ durable cursor")]
        SD["systemd<br/>watchdog + restart"]

        ACQ -- "ObservationBatch" --> STO
        STO -- "Accepted" --> ACQ
        STO -- "Committed" --> UPL
        UPL -- "Delivered" --> STO
        STO -- writes --> LOG
        UPL -- "reads (read-only)" --> LOG
        ACQ & STO & UPL -- "HealthStatus" --> BUS(("local DDS"))
        SD -. supervises .- ACQ & STO & UPL
    end
    CAN["can0"] --> ACQ
    UPL --> BRK["Broker"]
```

| Process | Owns | Never touches | Crash -> effect on peers |
|---|---|---|---|
| `dc-acquire` | CAN socket, clock, decoding | disk, external network | store and uplink continue; observations during the outage are lost and **counted** on restart (acquisition gap) |
| `dc-store` | log, cursor, sequence, cap | CAN, external network | acquire retains unaccepted batches in its bounded buffer and resends; uplink keeps draining what is already on disk |
| `dc-uplink` | MQTT connection, TLS, credentials | CAN, log writes | acquire and store continue; backlog grows on disk up to the cap |

Why processes instead of threads: P9. A memory bug in the TLS parser or MQTT client must not
corrupt the memory of the process writing the log. The cost (three binaries, IPC) is paid by
DDS, which already provides typed contracts, liveliness detection, and deadlines.

For bench and system tests, a **single-process mode** (`dauercollect`) also remains: the three
components in one process linked via the in-memory bus adapter. Same component code, different
composition (P10).

## 4. Event bus (DDS)

### 4.1 Role of DDS and what it does not do

DDS is the **control and short-haul transfer plane**: it carries observation batches from
acquisition to storage, plus progress, health, and state events among the three processes.

It is **not** durable storage. DDS `TRANSIENT`/`PERSISTENT` durability services do not replace
a log with `fsync`, CRCs, and power-cut recovery testing; keeping days of backlog in DDS
history would put the backlog in RAM, which is defect D-04. Long-term data lives in the log
([ADR-0002](adr/0002-data-and-control-plane.md)).

### 4.2 Topics

Types defined in versioned IDL (`idl/dauer/`), one module per contract version. Generated code
lives solely in the build directory.

| Topic | From -> To | Key | Contents |
|---|---|---|---|
| `dauer::acq::ObservationBatch` | acquire -> store | `acquire_instance` | `batch_id` (monotonic per instance), `boot_id`, observations (PGN, SA, SPN, raw value, monotonic, wall, clock quality), drops since prior batch by cause |
| `dauer::store::Accepted` | store -> acquire | `acquire_instance` | highest accepted (durable) `batch_id` |
| `dauer::store::Committed` | store -> uplink | `equipment` | highest durable sequence, lowest undelivered, log bytes, open gaps |
| `dauer::uplink::Delivered` | uplink -> store | `equipment` | highest sequence of the **contiguous delivered prefix** |
| `dauer::health::Status` | all -> all | `component` | mode, cause, counters, monotonic instant |

All progress events are **monotonic** (P8): they carry "up to here," and the receiver applies
`max`. Duplicates, reordering, and redelivery after restart are harmless.

### 4.3 QoS per topic

| Topic | Reliability | History | Resource limits | Durability | Deadline | Liveliness |
|---|---|---|---|---|---|---|
| `ObservationBatch` | RELIABLE | KEEP_ALL | 64 batches [provisional] | VOLATILE | 1 s (empty batch counts) | AUTOMATIC, lease 2 s |
| `Accepted` | RELIABLE | KEEP_LAST 1 | 1 per instance | TRANSIENT_LOCAL | -- | AUTOMATIC, lease 2 s |
| `Committed` | RELIABLE | KEEP_LAST 1 | 1 per equipment | TRANSIENT_LOCAL | 1 s | AUTOMATIC, lease 2 s |
| `Delivered` | RELIABLE | KEEP_LAST 1 | 1 per equipment | TRANSIENT_LOCAL | -- | AUTOMATIC, lease 2 s |
| `health::Status` | RELIABLE | KEEP_LAST 1 | 1 per component | TRANSIENT_LOCAL | 2 s | AUTOMATIC, lease 3 s |

Rationale for each choice, in one line:

- **KEEP_ALL + RESOURCE_LIMITS** on the sole data topic: the writer blocks (with a deadline)
  when storage falls behind -- that is the backpressure mechanism (P3), with a cap (P2);
- **KEEP_LAST 1 + TRANSIENT_LOCAL** on progress events: a restarting process receives the
  latest state on join without replaying history, and the value is monotonic;
- **DEADLINE** on periodic topics: "stopped publishing" becomes an event (`deadline missed`),
  not silence -- detects hangs even while the process is alive;
- **LIVELINESS** with a short lease: process death detected in seconds, independent of
  systemd.

### 4.4 Bus isolation

The bus exists strictly inside the host (RNF-50, F-44): discovery without multicast, peers
restricted to localhost, `lo` interface (or shared memory), dedicated DDS domain. The DDS
configuration is versioned and verified by an integration test that attempts discovery from
another network namespace and must fail.

### 4.5 DDS and the dependency rule

DDS is an **adapter**, just like SocketCAN and MQTT. The core knows only a bus port
(`bus::Publisher<Event>`, `bus::Subscriber<Event>`), with two adapters:

| Adapter | Use |
|---|---|
| `bus/dds` | production: IDL types <-> domain types, QoS from table 4.3 |
| `bus/inproc` | tests and single-process mode: bounded in-memory queues, deterministic delivery, identical cap and deadline semantics |

Domain and application never include DDS headers (RNF-62). Component tests run over
`bus/inproc` with no discovery, no network, and no wall-clock time.

## 5. Components

### 5.1 `dc-acquire`

```mermaid
flowchart LR
    CAN["CAN socket<br/>large SO_RCVBUF<br/>SO_RXQ_OVFL<br/>SO_TIMESTAMPING"] --> RX["RX thread<br/>epoll + decode"]
    RX -- "bounded SPSC ring" --> PUB["PUB thread<br/>builds batch every 50 ms"]
    PUB --> DDS["ObservationBatch"]
    ACC["Accepted"] --> PUB
```

- **RX thread** only reads and decodes. Zero allocations on the hot path (pre-allocated ring),
  no per-frame logging, waits on nothing except socket `epoll`.
- **Bounded ring** between RX and PUB. When full: RX drops the **newest** frame and counts it
  (`ring_full`). Dropping newest rather than oldest avoids disturbing frames that may already
  be in flight to storage and numbered in a batch.
- **PUB thread** builds batches and **retains them until the matching `Accepted`**. If storage
  restarts, unaccepted batches are resent (at-least-once until acceptance); storage
  deduplicates by `(acquire_instance, batch_id)`.
- **Time** (ADR-0006): kernel monotonic reception instant, wall-clock instant, `boot_id`, and
  clock quality read from the kernel. No internal decision uses wall-clock time.
- **States**: Normal, Silent (F-01), Overload (F-02, with hysteresis), Degraded-Interface
  (F-03/F-04, reopen with backoff), No-Storage (store lease expired: keeps collecting until
  ring fills).

### 5.2 `dc-store`

- **Segmented log** (ADR-0002): fixed-size segments [provisional: 4 MiB], binary records with
  CRC-32C, segment header with format version, `boot_id`, and first sequence. Reclaiming
  delivered data means deleting whole segments: O(1) per segment without rewriting pending
  data (fixes D-05).
- **Group commit** (ADR-0003): accumulates batches for up to 250 ms or 64 KiB [provisional],
  one write + `fdatasync` per group, then publishes `Accepted` and `Committed`. `fsync` is no
  longer per observation (fixes the disk factor of D-02).
- **Durable sequence** (ADR-0004): assigned here, at acceptance. The watermark lives in the
  durable cursor and is never derived from deletable log data (fixes D-01).
- **Durable cursor**: delivered-up-to, per-equipment watermark, last accepted batch per
  acquisition instance. Written to two alternating slots with generation number and CRC --
  updates without `rename`, and a mid-write cut leaves the prior slot intact.
- **Retention cap** (ADR-0005): upon exceeding the byte cap, applies the configured policy,
  writes a `GAP` record for the affected sequence range, and counts it. The gap reaches the
  consumer via uplink.
- **Memory**: only the active segment and small indices. Any backlog size leaves RSS unchanged
  (RNF-20); startup reads only the cursor and tail segment (RNF-21).
- **Lock**: exclusive lock on the log directory (`F_OFD_SETLK`) at startup (RF-12).
- **States**: Normal, Degraded-Disk (F-22/F-23: rejects batches with reason, holding back
  `Accepted` so acquisition buffers and then drops with counts), Cap-Active.

### 5.3 `dc-uplink`

- Reads the log **read-only**, starting from the delivered-up-to cursor, woken by `Committed`
  (with a safety timer in case an event is missed).
- **In-flight window** of N QoS 1 PUBLISH packets [provisional: 32]; maps packet id ->
  sequence range; out-of-order PUBACK is recorded, while `Delivered` advances only over the
  contiguous prefix (RF-24).
- **Batch per message** under versioned `v2` contract (future ADR): multiple observations and
  gaps per PUBLISH. The current `v1` topic remains available during migration.
- **Connection** as a state machine: Disconnected -> Connecting (exponential backoff with
  jitter, cap, no reset on first success -- F-36) -> Connected -> Draining. Every `connect`,
  TLS handshake, send, and wait has a monotonic deadline.
- **Permanent failure** on a message (F-35): moved to a dedicated quarantine file, counted,
  `Delivered` advances past it with a gap record -- the queue never stalls on a single
  message.
- **Credentials** via systemd `LoadCredential=`, never argv (RF-25).

## 6. Backpressure: where pressure stops

Complete chain, from kernel to broker. Every link has a cap and policy; pressure never
disappears without a counter.

| Link | Cap | When full | Counter |
|---|---|---|---|
| CAN socket (kernel) | configured `SO_RCVBUF` | kernel drops | `kernel_overflow` (`SO_RXQ_OVFL`) |
| RX->PUB ring | N frames [provisional] | drops newest | `ring_full` |
| unaccepted batches retained | M batches | PUB stops draining ring -> ring fills -> prior link | `unaccepted_batches` |
| DDS `ObservationBatch` history | 64 batches | `write` blocks with deadline | `bus_blocked_ms` |
| group commit | 64 KiB / 250 ms | flushes | `commit_latency` |
| on-disk log | byte cap (ADR-0005) | cap policy + `GAP` | `gap_sequences` |
| MQTT window | N in flight | pauses sending | `inflight_full_ms` |

Reading the chain: when the broker is down, pressure stops **at the disk** (link 6) without
touching acquisition. When the disk fails, pressure backs up to the acquisition ring (link 2)
and is counted there. The kernel socket overflows only if acquisition itself cannot keep up
with the bus -- which is a performance defect measured by RNF-10.

## 7. Supervision and health

- **systemd** is the supervisor: one unit per process, `Type=notify`, `WatchdogSec`
  [provisional: 10 s], `Restart=always` with `StartLimit*` to avoid tight restart loops.
  `sd_notify WATCHDOG=1` is sent by the main loop only **after real progress** (a processed
  batch or a checked idle tick) -- a dedicated watchdog thread does not detect hangs.
- **DDS** is the peer detector: liveliness and deadline generate events that transition the
  neighbor's mode (dead store -> acquire enters No-Storage).
- **`dauer.target`** groups the three units; startup order does not matter (each tolerates the
  absence of its peers, P1).

## 8. Target resource budget [provisional]

| Resource | acquire | store | uplink | Total |
|---|---|---|---|---|
| RSS | 24 MB | 24 MB | 32 MB | <= 96 MB (RNF-20) |
| Average CPU at 250 kbit/s, 100 % | 15 % | 10 % | 10 % | < 50 % of one core (RNF-10) |
| Disk writes | 0 | <= 2 GB/day | 0 | RNF-22 |

Numbers to be replaced by RNF-90 measurements, including the DDS footprint -- if the chosen
DDS does not fit, ADR-0001 returns to the table with real measurements in hand.

## 9. Code structure

See [07](07-directory-structure.md) and [08](08-responsibilities.md). In summary: the current
layers (`domain`, `acquisition`, `queue`, `serialization`, `uplink`, `platform`, `app`) remain;
new layers enter over time: `bus` (port + `dds` and `inproc` adapters), `store` (segmented
log, replacing `queue/journal`), `health`, `timebase`, and `apps/` gains one executable per
process alongside the single-process binary.

## 10. Migration in increments

Each increment lands via PR with the CI in [05](05-verification-and-ci.md) green and closes
the listed requirements. No increment starts before the previous one is merged into `main`.

| Inc. | Contents | Closes |
|---|---|---|
| M0 | Local CI + GitHub Actions, environment, `.gitattributes`, portable `.clangd`. **No C++ changes.** | E-01..E-06, RNF-64 |
| M1 | Frozen work (fuzzing, verification presets, D-06, D-07) re-evaluated and integrated; targeted fixes for D-01, D-09, D-14, and deterministic findings `N-01`..`N-09` on V1.0; responsibility decomposition + automated architecture map; continuous delivery (`release.yml` + `package.sh`) | D-01, D-06, D-07, D-09, D-14, N-01..N-09 (N-05 full DNS in M4; N-07 CRC ack in M3) |
| M2 | Fault and pressure bench (injected disk, injected network, bus load via DauerSim/`cangen`), **measuring V1.0** -- `[provisional]` numbers become measured | RNF-90, baseline |
| M3 | `store`: segmented log, group commit, durable cursor, retention cap, still single-process | D-04, D-05, RNF-14, RNF-20, RNF-21 |
| M4 | `bus` port + `inproc` adapter; acquisition and uplink on separate threads with bounded queues; in-flight window and backoff in uplink | D-02, D-03, RNF-12, RNF-13 |
| M5 | DDS spike on target (memory, CPU, cross-compile) -> confirms ADR-0001 -> `bus/dds` adapter, three processes, systemd units with watchdog | D-11, RNF-40, RNF-50 |
| M6 | Time model, TLS, credentials, metrics, v2 contract | D-08, D-10, RF-25, RF-31 |

The order follows risk: first the safety net (M0), then critical fixes already affecting V1.0
(M1), then measuring before redesigning (M2), and only then structural changes.
