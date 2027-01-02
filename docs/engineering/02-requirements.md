# 02 -- Requirements

Requirements for DauerCollect beyond V1.0, derived from the diagnostics
([01](01-diagnostics.md)). Every requirement has a stable identifier, traces back to the
finding that motivated it, and states **how it will be verified** -- a requirement without
verification is a wish.

## Organizing premise

**Failure is the normal operating state, not the exception.** In the field, the network drops
several times a day, the clock starts wrong, the disk fills up and wears out, power vanishes
mid-write, and the bus alternates between silent and saturated. Every requirement below is
written for that environment; the happy path is a special case.

Drafting consequences:

- "must work" is not enough; each requirement states what happens **when** something fails;
- data loss is allowed **only** where explicitly declared by a requirement, and is always
  counted;
- every resource bound has a number, even if provisional, and provisional numbers are marked.

## Reference environment

| Item | Reference value | Source |
|---|---|---|
| Target | Raspberry Pi Zero 2 W: 4x Cortex-A53 1 GHz, 512 MB, microSD, 2.4 GHz Wi-Fi, no RTC | [HARDWARE_RESEARCH.md](../HARDWARE_RESEARCH.md) |
| Bus | J1939 at 250 kbit/s (peak 500 kbit/s, J1939-14) | SAE J1939 |
| Network | Rural Wi-Fi or cellular: RTT 50--500 ms, loss 0--10 %, outages from minutes to days | field premise |
| Power | Unannounced cut at any instant | field premise |
| Storage | 8--32 GB microSD, `fsync` 2 to 50 ms, write wear | field premise |

Values marked **[provisional]** depend on on-target measurement (see RNF-90).

## Minimal glossary

- **Observation**: an SPN decoded from a frame, with timestamp and clock quality.
- **Acceptance**: the moment an observation becomes durable (written and synced to the log).
  Before acceptance, loss is allowed but counted; afterward, it is not.
- **Delivery**: broker confirmation (PUBACK) for an accepted observation.
- **Declared gap**: a sequence range that the collector explicitly reports as lost.

---

## Functional requirements

### Acquisition

| ID | Requirement | Verification | Source |
|---|---|---|---|
| RF-01 | Read J1939 frames from a SocketCAN interface and decode PGNs/SPNs from the configured table. | unit + decode fuzz; vcan bench | V1.0 |
| RF-02 | Discard non-extended, RTR, and error frames; 0xFF/0xFE markers do not become measurements. | unit + fuzz | V1.0 |
| RF-03 | Record per interface: frames received, decoded, ignored (unknown PGN), and **dropped by kernel** (`SO_RXQ_OVFL`). | vcan integration under saturation | D-03 |
| RF-04 | Record bus state (error-active, error-passive, bus-off) from SocketCAN error frames, and bus silence (no frame for a configurable interval). | vcan integration with fault injection | failure model |
| RF-05 | Every observation carries: monotonic reception instant, wall-clock instant, boot identifier, and **clock quality** (synchronized, unsynchronized, step detected). | unit with fake clock | D-08 |

### Acceptance and storage

| ID | Requirement | Verification | Source |
|---|---|---|---|
| RF-10 | Every observation is either accepted or counted as dropped, never both and never neither. | property: received = accepted + dropped | D-03 |
| RF-11 | Sequence is assigned at acceptance, per equipment, strictly increasing **across restarts, crashes, compaction, and empty queues**. | restart test with empty queue; crash test | **D-01** |
| RF-12 | The log accepts writes from a single process; a second instance on the same log refuses to start with a clear message. | integration: two instances | D-09 |
| RF-13 | Identity (fleet, equipment) has both alphabet **and length** bounded at the boundary so the MQTT topic always fits the protocol. | unit + fuzz | D-07 |
| RF-14 | Configurable storage cap (bytes) with an explicit policy when reached (ADR-0005), producing a declared gap, counter, and event. | full-disk test | D-04 |
| RF-15 | Startup recovers the log after any power cut, truncating only the invalid tail, and records how many bytes and records were truncated. | replay fuzz + crash test | V1.0 |

### Delivery

| ID | Requirement | Verification | Source |
|---|---|---|---|
| RF-20 | Publish accepted observations over MQTT 3.1.1 QoS 1, at-least-once, in sequence order per equipment. | contract test against Mosquitto | V1.0 |
| RF-21 | Maintain up to N in-flight publishes (configurable window) and batch multiple observations per message under a versioned contract. | contract + load test | **D-02** |
| RF-22 | Reconnect with exponential backoff with jitter, configurable cap, and timeouts on every network operation. | fault-injected network test (refusal, dead route, latency) | D-03 |
| RF-23 | Distinguish transient failures (network, broker) from permanent failures (rejected message); permanently failing messages move to counted quarantine without blocking the queue. | unit + contract | D-13 |
| RF-24 | Confirm to storage only the **contiguous delivered prefix**; out-of-order delivery within the window never confirms past the first hole. | property | invariant 3 |
| RF-25 | Uplink uses TLS and reads credentials from a file / systemd credential, never from the command line. | integration with TLS broker | D-10 |

### Operation, health, and control

| ID | Requirement | Verification | Source |
|---|---|---|---|
| RF-30 | Each component exposes an operating mode (Normal, Degraded-Network, Degraded-Disk, Degraded-Clock, Overload, Shutting-Down) and publishes it on every transition. | state machine unit + integration | failure model |
| RF-31 | Metrics: queue depth and age, log bytes, free disk, frames by state, drops by cause, delivery throughput and latency, reconnects, clock state. | integration | D-11 |
| RF-32 | Supervision: each process notifies the systemd watchdog only when its loop makes progress; a non-progressing component is restarted. | injected-hang test | D-11 |
| RF-33 | Orderly shutdown with a guaranteed time ceiling regardless of network state. | blocked-network + SIGTERM test | D-15 |
| RF-34 | Entire configuration validated at startup, reporting all errors at once; nothing invalid reaches execution. | unit + config fuzz | D-14 |
| RF-35 | Structured logging to journald on state transitions, never per cycle. | inspection + test | V1.0 |

---

## Non-functional requirements

Written as **quality scenarios**: stimulus source, stimulus, environment, expected response,
and measure. The measure is what CI or the hardware bench verifies.

### Reliability and durability

| ID | Scenario | Measure |
|---|---|---|
| RNF-01 | Power cut at an arbitrary instant, in any mode. | 0 accepted observations lost; 0 repeated sequences after restart. |
| RNF-02 | Power cut before acceptance. | loss bounded to at most **250 ms** of observations [provisional] (group-commit window, ADR-0003). |
| RNF-03 | Process killed (`SIGKILL`) at every enumerated write point of the log, including during compaction/segment removal. | 0 accepted observations lost; log opens on the first attempt. |
| RNF-04 | Arbitrary bytes in the log file (corruption, editing). | startup never fails due to content; zero undefined behavior (fuzz + UBSan). |
| RNF-05 | Disk full, `EIO`, or read-only remount. | process **does not exit**; enters Degraded-Disk; acquisition continues with bounded buffer and counted drops; recovers automatically when disk returns. |

### Performance and pressure

| ID | Scenario | Measure |
|---|---|---|
| RNF-10 | Bus at 100 % load at 250 kbit/s (~1,850 frames/s) for 24 h on target. | 0 kernel-dropped frames attributable to the collector; average CPU < 50 % of one core [provisional]. |
| RNF-11 | 500 kbit/s burst for 60 s. | drops counted and reported; no process crash; recovery without intervention. |
| RNF-12 | Uplink slow, dropping packets, or offline for any duration. | acquisition and acceptance rates **unchanged** (complete isolation between delivery and acquisition). |
| RNF-13 | Uplink available with 300 ms RTT. | delivery throughput >= **3x** average acceptance rate [provisional], so backlogs drain. |
| RNF-14 | 7-day backlog on disk when connectivity returns. | draining writes O(1) bytes per delivered observation (no quadratic compaction, D-05); acquisition unaffected during drain. |

### Resources

| ID | Scenario | Measure |
|---|---|---|
| RNF-20 | Any backlog size. | total RSS across all processes <= **96 MB** [provisional], **independent** of backlog size (no backlog in RAM, D-04). |
| RNF-21 | Restart with a log of any size. | collecting again in <= **5 s** [provisional], independent of log size. |
| RNF-22 | Continuous operation. | microSD writes <= **2 GB/day** [provisional] at 57 observations/s; compact binary records and group commit. |
| RNF-23 | Every queue, buffer, window, and table. | bounded by configuration; no structure grows without a cap. |

### Time

| ID | Scenario | Measure |
|---|---|---|
| RNF-30 | Boot without network (wrong wall clock). | 100 % of observations tagged with clock quality; monotonic instant + boot id always present, enabling post-hoc correction. |
| RNF-31 | Wall-clock step (NTP, manual adjustment). | step detected and logged; no internal decision (timeouts, backoff, keep-alive) uses wall-clock time. |

### Observability and operations

| ID | Scenario | Measure |
|---|---|---|
| RNF-40 | Hung component (no progress). | detected within <= **10 s**; restarted by systemd; event logged. |
| RNF-41 | Any drop, gap, or quarantine. | appears in a counter **and** in transition logs **and** in the data stream (declared gap) -- never only one of them. |
| RNF-42 | Field operator with only `journalctl` and `systemctl`. | state of every component and root cause of the last failure readable without extra tools. |

### Security

| ID | Scenario | Measure |
|---|---|---|
| RNF-50 | Attacker on the same Wi-Fi network. | internal bus (DDS) **unreachable** from outside the host; uplink over TLS; no credentials in argv, another process's environment, or logs. |
| RNF-51 | Malicious input on CAN bus, broker, or disk. | zero out-of-bounds reads, zero UB, zero unbounded allocations (fuzz + sanitizers in CI). |
| RNF-52 | Running as a service. | least-privilege systemd hardening preserved (DynamicUser, ProtectSystem, syscall filter) per process. |

### Maintainability, testability, and portability

| ID | Scenario | Measure |
|---|---|---|
| RNF-60 | Any test in the repository. | deterministic: no wall clock, no randomness, no order dependency; identical input yields identical result. |
| RNF-61 | Every failure mode in [03](03-failure-model.md). | has at least one automated test that injects it; the failure-model table points to the test. |
| RNF-62 | Domain and application layers. | include no DDS, Linux, socket, file, or MQTT headers (enforced by layer-dependency gate in CI). |
| RNF-63 | Build. | x86_64 and aarch64; tests running on aarch64 (native arm64/QEMU in CI, real target on bench). |
| RNF-64 | C++ code change. | merges only via PR with all required checks green ([05](05-verification-and-ci.md)). |

### Pending measurement

| ID | Requirement |
|---|---|
| RNF-90 | Before locking `[provisional]` values: measure on target microSD `fsync`, write throughput, typical field RTT, real machine observation rate, and memory footprint of the chosen DDS. Each measured number replaces its provisional value here, with date and method. |

## Explicitly out of scope

- consumer/backend (Go) -- separate product;
- multiple physical machines per collector -- architecture does not prevent it, not a current
  requirement;
- remote configuration over the broker -- expands attack surface and requires its own design;
- persistence via DDS durability service -- see [ADR-0002](adr/0002-data-and-control-plane.md)
  for why.
