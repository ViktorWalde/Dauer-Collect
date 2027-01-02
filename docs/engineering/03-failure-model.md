# 03 -- Failure Model

Inventory of failure modes that the architecture ([04](04-architecture.md)) must handle as
**normal operation**. Simplified FMEA format: for each failure, how it is detected, what the
system does, which requirement covers it, and **which test proves it** (RNF-61: a failure mode
without a test is not handled, only described).

Field probability: **A** (daily or continuous), **M** (weekly/monthly), **B** (rare, but
catastrophic if mishandled).

"Test" column: `U` unit, `P` property/fuzz, `I` integration (vcan, broker, real disk), `F`
fault injection, `C` load/soak, `K` crash (`SIGKILL`/power cut). Concrete test names are added
as they are implemented.

## CAN bus

| # | Failure | Prob. | Detection | Response | Req. | Test |
|---|---|---|---|---|---|---|
| F-01 | Silent bus (machine off, loose cable) | A | no frame for interval | `Silent` state published; uplink keep-alive continues; nothing dropped | RF-04 | I |
| F-02 | Burst above read capacity | M | `SO_RXQ_OVFL` | drops counted by cause; `Overload` mode with hysteresis | RF-03, RNF-11 | C |
| F-03 | Bus-off / error-passive | M | SocketCAN error frames | state published; reopen with backoff if interface drops | RF-04 | F |
| F-04 | Interface disappears (USB adapter unplugged) | M | `ENODEV`/`ENETDOWN` on read | acquisition enters `Degraded`, reopens with backoff; **process does not exit** | RF-04 | F |
| F-05 | Malformed frame, unknown PGN, length > 8 | A | decoding | ignored and counted | RF-02 | P (`fuzz_j1939`), U (`tests/acquisition_tests.cpp`: PGN and SA filters, `N-03`) |
| F-06 | ECU repeating frozen value | M | out of collector scope | raw value published as-is; detection belongs to consumer | -- | -- |

## Time

| # | Failure | Prob. | Detection | Response | Req. | Test |
|---|---|---|---|---|---|---|
| F-10 | Boot without RTC and without NTP (wrong wall clock) | A | `adjtimex`/sync state | observations tagged `unsynchronized`; monotonic + boot id always present | RF-05, RNF-30 | U (fake clock) |
| F-11 | Wall-clock step | A | wall vs monotonic delta | `step` event with magnitude; internal deadlines strictly monotonic | RNF-31 | U |
| F-12 | Wall clock moving backwards | M | same | same; sequence never depends on wall clock | RF-11 | U |

## Storage

| # | Failure | Prob. | Detection | Response | Req. | Test |
|---|---|---|---|---|---|---|
| F-20 | Power cut mid-record write | A | CRC/incomplete record on open | truncates tail, counts bytes and records | RF-15, RNF-01 | K (`tests/crash_safety_tests.cpp`), U (`tests/queue_tests.cpp`: line cap `N-06`, sync after truncate `N-07`) |
| F-21 | Power cut during segment create/delete or cursor write | M | inconsistent segment layout on open | deterministic recovery to last consistent state | RNF-03 | K |
| F-22 | Disk full | M | `ENOSPC` | `Degraded-Disk`; cap policy (ADR-0005); **process keeps running** | RF-14, RNF-05 | F (small filesystem) |
| F-23 | `EIO` / bad sector / read-only remount | M | `write`/`fsync` error | `Degraded-Disk`; periodic retry; acquisition runs with bounded buffer | RNF-05 | F |
| F-24 | Slow `fsync` (worn card) | A | measured commit latency | group commit absorbs; latency metric; alarm above threshold | RNF-02 | C |
| F-25 | Intact but tampered record (recomputed CRC) | B | semantic validation | record rejected without UB; truncation counted | RNF-04 | P (`fuzz_journal_record`, `fuzz_journal_replay`), U (`tests/domain_tests.cpp`, `tests/serialization_tests.cpp`: `D-06`, `N-09`) |
| F-26 | Two instances on the same log | B | file lock | second instance refuses to start | RF-12 | I (`tests/queue_tests.cpp`, `tests/crash_safety_tests.cpp`: exclusive `.lock` and release after `SIGKILL`, `D-09`) |
| F-27 | Multi-day backlog | M | depth/age | nothing in RAM beyond window; O(1) drain per item | RNF-14, RNF-20 | C |

## Network and broker

| # | Failure | Prob. | Detection | Response | Req. | Test |
|---|---|---|---|---|---|---|
| F-30 | Broker refuses connection | A | `ECONNREFUSED` | backoff with jitter; `Degraded-Network` | RF-22 | I (`tests/uplink_tests.cpp`: exponential backoff with jitter `N-08`, incoming packet cap `N-01`, multi-candidate budget `N-04`) |
| F-31 | Dead route (Wi-Fi without internet) | A | connect timeout expires | same; **acquisition unaffected** | RNF-12 | F (injected network) |
| F-32 | High latency / packet loss | A | measured RTT and retransmissions | in-flight window absorbs; metrics | RF-21, RNF-13 | F |
| F-33 | Connection drops with in-flight publishes | A | socket error | resend unacknowledged messages (duplicates acceptable) | RF-20, RF-24 | F |
| F-34 | PUBACK for wrong id / out of order | M | packet id check | confirm contiguous prefix only | RF-24 | P (`fuzz_mqtt_codec`), U (`tests/uplink_tests.cpp`: reserved flags, `CONNACK`, mismatched `PUBACK`, `N-09`) |
| F-35 | Broker permanently rejects message | B | repeated CONNACK/close for the same message | counted quarantine; queue advances | RF-23 | I |
| F-36 | Flapping connection (up and down in seconds) | A | reconnect count | backoff does not reset on first success; mode hysteresis | RF-22 | F |
| F-37 | DNS failure | A | bounded-timeout `getaddrinfo` | same as F-31 | RF-22 | F |
| F-38 | Invalid / expired TLS certificate | M | handshake | `Degraded-Network` with explicit cause; never falls back to plaintext | RF-25 | I |

## Process and internal bus (DDS)

| # | Failure | Prob. | Detection | Response | Req. | Test |
|---|---|---|---|---|---|---|
| F-40 | Component crashes | M | DDS liveliness + systemd | systemd restarts; peers enter waiting mode with bounded buffer | RF-32 | K |
| F-41 | Component alive but hung | B | watchdog without progress | systemd kills and restarts in <= 10 s | RNF-40 | F (injected hang) |
| F-42 | Slow storage: acquisition produces faster than acceptance | M | DDS resource limits full (`RESOURCE_LIMITS`) | acquisition drops **with counting** in its own buffer, never blocks CAN reads | RF-10 | C |
| F-43 | Slow uplink: fails to consume | A | -- (decoupled by log) | zero effect on acquisition/acceptance | RNF-12 | C |
| F-44 | DDS exposed on network (multicast discovery over Wi-Fi) | M | configuration | host-only discovery (loopback/shared memory); config test in CI | RNF-50 | I |
| F-45 | IDL type version mismatch across processes | M | DDS type (XTypes) / topic version | process rejects peer and reports; never misinterprets | ADR-0001 | I |
| F-46 | Out of memory | B | cgroup `MemoryMax` | every buffer bounded; OOM is a bug, not an operating mode | RNF-20, RNF-23 | C |
| F-47 | `SIGTERM` with blocked network | A | -- | shutdown within bounded ceiling | RF-33 | F |

## Configuration and operations

| # | Failure | Prob. | Detection | Response | Req. | Test |
|---|---|---|---|---|---|---|
| F-50 | Invalid configuration | M | full validation at startup | refuses to start, reports all errors at once | RF-34 | P (`fuzz_config`), U (`tests/app_tests.cpp`: error accumulation and cross-validation, `D-14`) |
| F-51 | Valid but inconsistent config (log cap smaller than one segment) | B | cross-validation | same | RF-34 | U |
| F-52 | Upgrade with older log format on disk | M | version in segment header | reads prior format or refuses with clear message; never reinterprets | RNF-04 | I |

## Reading the model

Three rules emerge from this table and become architectural principles:

1. **No I/O failure terminates a process.** A process exits on a bug (invariant violation),
   never on environment errors. Bad environment becomes a degraded operating mode.
2. **Whoever reads hardware waits for nobody.** Acquisition depends only on CAN and its own
   buffer; everything downstream can stall without taking it down.
3. **Every loss has a declared location and a counter.** Before acceptance: the acquisition
   buffer and the kernel socket. After acceptance: only the retention cap policy (ADR-0005),
   with a declared gap.
