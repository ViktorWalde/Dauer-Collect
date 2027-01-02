# 01 -- Current State Diagnostics

Snapshot of the project on 2026-12-10, at commit `8dc172e` (V1.0/MVP). Baseline for
requirements ([02](02-requirements.md)), the failure model ([03](03-failure-model.md)), and
the target architecture ([04](04-architecture.md)).

## Method

| Source | What was done |
|---|---|
| Documentation | full read of README, OVERVIEW, ARCHITECTURE, MAP, HARDWARE_RESEARCH, and DauerSim |
| Code | full read of `src/`, `include/`, `apps/`, `tests/support/`, CMake, presets, CI, and scripts |
| Execution | `debug` and `debug-asan` presets (7/7 passing); `check-format` + `tidy` gates (passing, clang-tidy 23) |
| Execution against real broker | two consecutive runs of the binary over the same journal, Mosquitto 2 in a container |
| Exploratory fuzzing | seven property-based targets; work **frozen** in `git stash` (see "Frozen work") |
| Environment | host toolchain, VS Code extensions, git and clangd configuration |

Severity classification, from a field perspective:

- **Critical** -- loses accepted data, or loses data without counting it, during normal or
  probable operation;
- **High** -- loses data or crashes the collector under a plausible failure;
- **Medium** -- degrades operation, diagnostics, or security;
- **Low** -- hygiene.

Each finding has an identifier `D-nn` (code) or `E-nn` (environment/process), referenced by
requirements and the failure model.

## What works well and must be preserved

It is a substantial foundation, and the target architecture builds directly on it:

- **genuine ports and adapters**: the core knows nothing of Linux, disk, or network; the
  "broker unreachable" scenario test runs without a socket;
- **durability discipline** in the journal: append-only, per-line CRC, tail truncation,
  compaction with `fsync` + `rename` + directory `fsync`, directory `fsync` on open;
- **`ack` only after PUBACK**, with PUBACK verified by packet identifier;
- **rigorous build**: broad `-Werror`, clang-tidy with `WarningsAsErrors`, sanitizers with
  `-fno-sanitize-recover=all`, pinned tool versions in CI, `ci-local.sh` in a container;
- **documentation that explains why**, with named invariants -- which made this diagnostic
  possible.

## Code and architecture findings

### D-01 [Critical] Sequence resets to 1 after the queue drains -- confirmed

`restore_sequences` (`apps/dauercollect.cpp`) only inspected **pending** readings recovered
from the journal. Once everything was published and acknowledged, replay ended with an empty
queue, compaction wrote an empty file, and the sequence generator restarted from zero.

Evidence (real run, Mosquitto broker, same journal, two 15-cycle runs):

```text
received sequences: 1 2 3 4 5 6 7 8 9 10 11 12 1 2 3 4 5 6 7 8 9 10 11 12
```

Impact: the contract states that the consumer deduplicates by `sequence`. A correct consumer
discards the **entire** second run as duplicates. Invariant 5 ("sequence never regresses, not
even across restarts") is violated on the most common operational path -- restarting with an
up-to-date queue -- rather than an edge case. The document asserts the invariant; no test
exercised it on an empty queue.

Root cause: the sequence watermark was not durable state; it was derived from data that
compaction itself deletes.

**Fixed in M1 (on V1.0):** `JournalReadingQueue` tracks `last_sequences_` per equipment and
persists CRC-protected watermarks (`S <crc> <fleet> <equipment> <seq>`) during compaction,
including when the queue drains empty; `restore_sequences` (`apps/dauercollect.cpp`) seeds
`SequenceGenerator` from `queue.last_sequences()`. Verified in `tests/queue_tests.cpp`
("journal preserves sequence after drain and compaction (D-01)"),
`tests/crash_safety_tests.cpp`, and `fuzz/journal_replay_fuzz.cpp`. Definitive assignment in
the segmented log cursor remains planned in [ADR-0004](adr/0004-durable-sequence.md) (M3).

### D-02 [Critical] Publish throughput is lower than ingress rate, even on a healthy network

Analysis, to be measured on target. Just the five supported PGNs from a single ECU produce:

| PGN | Period | SPNs | Readings/s |
|---|---|---|---|
| EEC1 | 50 ms | 2 | 40 |
| ET1 | 1 s | 2 | 2 |
| EFL/P1 | 500 ms | 2 | 4 |
| LFE | 100 ms | 1 | 10 |
| DD | 1 s | 1 | 1 |
| **total** | | | **57** |

Publishing is *stop-and-wait*: one PUBLISH at a time, waiting for PUBACK before the next, with
one `fsync` on `push` and another on `ack`. Maximum throughput is `1 / (RTT + 2 * fsync)`. To
keep up with 57 readings/s, RTT would have to stay below **~17 ms** even with zero-cost
`fsync` -- infeasible on rural Wi-Fi or cellular networks (50 to 500 ms). Consequence: the
backlog grows **while the network is working**, and the unbounded queue (D-04) turns that into
a full disk.

### D-03 [Critical] Acquisition and publishing share one thread: slow network drops CAN frames silently

The main loop runs `collect` and then `flush` on the same thread. While `publish` blocks on
the network -- up to `operation_timeout` (5 s) per reading, or `connect_timeout` (5 s) per
connection attempt -- nobody reads the CAN socket.

- The socket receive buffer uses the kernel default (`net.core.rmem_default` = 212,992 bytes
  on this machine), holding on the order of hundreds of frames. A J1939 bus at 250 kbit/s
  under typical load delivers hundreds to thousands of frames per second: the buffer overflows
  in a fraction of a second.
- With an **unreachable** broker (dead route, Wi-Fi associated without internet), each cycle
  retries connection and waits 5 s, **without backoff**. The collector drops down to at most
  `--max-readings` per 5 s window.
- `SO_RXQ_OVFL` is not enabled, so kernel drops are **invisible**: no counter, log, or metric.

This does not violate invariant 1 (a dropped frame was never "accepted"), which makes it worse:
silent data loss before the durability boundary, in the exact scenario the project exists to
survive. The `vcan-demo.sh offline` demo hides the issue because it stops the broker with
`docker stop` (instant connection refused), not a dead route.

### D-04 [Critical] Unbounded queue and full backlog in RAM: one offline day crashes the target

The missing disk cap is already documented ([ARCHITECTURE.md](../ARCHITECTURE.md)). The
diagnostic adds a memory aggravator: replay loads the **entire** pending backlog into
`std::deque<Reading>`. On the target (Raspberry Pi Zero 2 W, 512 MB):

| Quantity | Estimate for 24 h offline at 57 readings/s |
|---|---|
| readings | ~4.9 million |
| journal (~145 B per reading) | ~710 MB |
| RAM on replay (~130 B per `Reading`; 16+ char identity allocates on heap) | ~640 MB |

The collector dies from OOM **during startup**, systemd restarts it, startup dies again: a
crash loop that never resumes collecting while intact data sits on disk. The same applies when
`write` fails on a full disk (D-12).

### D-05 [High] Compaction costs O(backlog) every 1024 acknowledgments

`compact()` rewrites the **entire** pending set every `compaction_threshold` (1024) `ack`
calls. Draining a backlog of N readings writes O(N^2 / 1024) bytes. With the D-04 backlog,
every compaction rewrites hundreds of megabytes -- right when connectivity returns and the
collector needs to drain rapidly -- and accelerates microSD wear.

### D-06 [High] Undefined behavior parsing timestamps outside 1677..2262 -- found by fuzzing

`Timestamp` is `system_clock::time_point`, which on libstdc++ counts 64-bit nanoseconds
(1677-09-21 to 2262-04-11). `parse_iso8601_utc` accepted any 4-digit year and converted
milliseconds to nanoseconds without bounds checking: signed integer overflow. UBSan confirms:

```text
chrono.h:231: runtime error: signed integer overflow: -62167219200000 * 1000000
```

In practice, `0000-01-01T00:00:00.000Z` was parsed as `1753-08-29T22:43:41.128Z`. Reachable
from disk (a record with a valid CRC and an out-of-range year).

**Fixed in M1:** the parser rejects timestamps the clock cannot represent. The test
"timestamp never wraps to another instant (D-06)" in `tests/domain_tests.cpp` failed before
the fix.

### D-07 [High] MQTT encoder silently truncates length fields -- found by fuzzing

- `append_string` performed `static_cast<uint16_t>(size)`: a 65,536-byte topic was encoded
  with length 0, and the broker parsed the topic bytes as the rest of the packet.
- `encode_remaining_length` above 268,435,455 produced a 4-byte varint with the continuation
  bit set on the final byte -- unparseable.

`Equipment` does not cap identity length, so an oversized `--fleet` reached the encoder.
**Encoder fixed in M1:** it rejects oversized inputs with `std::length_error`, and `publish`
translates that into a delivery failure, retaining the reading in the queue. The test "codec
rejects lengths that the protocol cannot represent (D-07)" in `tests/uplink_tests.cpp` failed
before the fix.

**Still open:** length cap at the domain boundary (RF-13). Until then, an overly long identity
causes every publish to fail explicitly and grows the queue rather than sending a malformed
packet to the broker.

### D-08 [High] Acquisition timestamp comes from a clock the target does not have

The Raspberry Pi Zero 2 W has no RTC. Until NTP synchronizes (which requires the network that
may be absent in the field), `system_clock::now()` returns the timestamp saved at last
shutdown or the image build date. The collector stores and publishes those readings as if the
timestamp were trustworthy; a subsequent clock step (synchronization) is also unrecorded.
There is no clock-quality indicator attached to the data.

### D-09 [High] Nothing prevents two processes from writing the same journal

There was no `flock`/`F_OFD_SETLK` on the journal. A second instance (systemd service + manual
run, or two units sharing `--journal`) interleaved lines and `ack` entries confirmed the wrong
reading -- silent loss by design.

**Fixed in M1:** `JournalReadingQueue` acquires `::flock(LOCK_EX | LOCK_NB)` on a companion
`.lock` file (which survives `compact()`/`rename()` and is released by the kernel even on
`SIGKILL`), rejecting a second open in the same process or a concurrent process. Verified in
`tests/queue_tests.cpp` and `tests/crash_safety_tests.cpp` (including release after `SIGKILL`,
`F-26`).

### D-10 [Medium] Credentials on the command line and plaintext uplink

`--password` is visible in `/proc/<pid>/cmdline`, `ps`, and the systemd unit file. The uplink
is plaintext TCP. Acceptable as a declared V1.0 choice; not acceptable for field deployment.

### D-11 [Medium] Hung process is never detected

The unit uses `Type=exec`, with no `WatchdogSec` and no `sd_notify`. A process that is alive
but wedged (unexpected block, non-progressing loop) is never restarted. There are no metrics:
queue depth, oldest item age, dropped frames, and uplink state exist only as transition log
lines.

### D-12 [Medium] Disk failure terminates the process

`push` throws on `write`/`fsync` errors (`ENOSPC`, `EIO`, read-only remount); the exception
unwinds to `main` and the process exits. There is no degraded mode ("disk unavailable: collect
into bounded memory, count drops, alert"). Combined with `Restart=always`, it becomes a crash
loop.

### D-13 [Medium] One unpublishable reading blocks the queue forever

`flush` stops on the first failure, by design (ordering). If the failure is **permanent** for
that reading (packet rejected by encoder, topic rejected by broker), the queue never advances
again: there is no distinction between transient failure (network) and permanent failure
(poison message), and no quarantine.

### D-14 [Medium] Configuration accepts values that only fail later

`--journal ""`, `--broker-port 0`, huge or invalid identities passed `parse_config` and only
failed inside `run`. The error surfaced eventually, but late and with a misleading message.

**Fixed in M1:** `parse_config` (`src/app/config.cpp`) accumulates all errors at once (RF-34)
and validates at startup `--broker-port 0`, `--broker-host ""`, `--journal ""`, empty or
over-length (`>= IFNAMSIZ`) `--can-interface`, `--password` without `--username`, and
`domain::Equipment{fleet, equipment}`. Verified in `tests/app_tests.cpp`.

### D-15 [Low] Shutdown can wait for an entire cycle

`sleep_for` resumes after `EINTR`; a `SIGTERM` during sleep or a blocked `publish` waits up to
`cycle_interval` + 5 s + 5 s. It fits inside `TimeoutStopSec=30s`, but the design does not
guarantee a ceiling.

### D-16 [Low] One identity per process

Multiple ECUs or multiple machines require multiple processes, each with its own journal and
MQTT connection. Already recorded as out of scope for V1.0.

## Additional deterministic findings from V1.0 review (`N-01`..`N-09`)

Addendum produced on 2026-12-30 at commit `ba87564` (full read of `apps/`, `src/`, and core
headers), covering deterministic defects in security, temporal integrity, availability,
exception safety, and protocol contracts not listed in `D-01`..`D-16`.

| # | Severity | Summary | M1 fix and evidence |
|---|---|---|---|
| N-01 | Critical | Remote OOM with 5 bytes in the MQTT client (`remaining_length` up to 256 MiB allocated before validation; RNF-51) | **Fixed in M1:** `MqttReadingPublisher` caps incoming packets at `max_incoming_remaining_length = 16` bytes before allocating `buffer`. Tested with a loopback server sending `\x20\xFF\xFF\xFF\x7F` in `tests/uplink_tests.cpp`. |
| N-02 | Critical | Acquisition timestamp corrupted by batched `fsync()` (SPNs from the same CAN frame received distinct timestamps) | **Fixed in M1:** `SocketCanReadingSource` enables `SO_TIMESTAMPNS` and reads via `::recvmsg()` (falling back to `system_clock::now()` at frame arrival), storing `TimestampedSignal` in `ready_`. Tested via `socketpair` in `tests/acquisition_tests.cpp`. |
| N-03 | Critical | No `CAN_RAW_FILTER`, and ignored frames consumed `frames_per_batch`, triggering `sleep(200ms)` on a full socket | **Fixed in M1:** installs `CAN_RAW_FILTER` in the kernel for supported PGNs (`build_pgn_filters()`), separates decoded frame budget from ignored-frame cap, and exposes `ReadingSource::has_pending_data()`, checked before `sleep_for` in `apps/dauercollect.cpp`. Tested in `tests/acquisition_tests.cpp` and `tests/app_tests.cpp`. |
| N-04 | High | Dual-stack IPv6 -> IPv4 fallback defeated by a single shared `deadline` consumed by the first candidate | **Fixed in M1:** `candidate_deadline()` divides the `connect_timeout` budget across remaining `addrinfo` candidates in `src/uplink/tcp_transport.cpp`. Tested in `tests/uplink_tests.cpp`. |
| N-05 | High | Synchronous `getaddrinfo()` without timeout (DNS stalls can exceed `TimeoutStopSec=30s`) | **Mitigated in M1 / open for M4 (F-37):** `resolve_broker()` tries a fast `AI_NUMERICHOST \| AI_NUMERICSERV` path for literal IP addresses without invoking DNS; asynchronous bounded-timeout DNS for hostnames remains in M4 (`F-37`). |
| N-06 | High | `JournalReadingQueue::replay()` had no line-length cap (`pending_text` could grow until OOM without `\n`) | **Fixed in M1:** `max_journal_line_length = 8192` bytes cap in `replay()` (for both newline-terminated and unterminated lines), truncating the tail at `valid_offset`. Tested in `tests/queue_tests.cpp`. |
| N-07 | High | Four fragilities in `JournalReadingQueue`: `compact()` closed `descriptor_` before reopening, `remove()` without `std::error_code` inside `catch`, `O_APPEND`/`sync_on_write` mismatch, and `ftruncate` without `fsync`; `A\n` line without CRC | **Items 1..3 fixed in M1:** constructor uses `O_APPEND`, `compact()` opens the new descriptor before closing the old one, honors `sync_on_write`, uses `std::error_code` on `remove()`, and `replay()` syncs after `ftruncate` when `sync_on_write` is enabled. Item 4 (CRC/sequence on `ack`) is structurally resolved by the binary WAL in M3. Tested in `tests/queue_tests.cpp`. |
| N-08 | Medium | Hot reconnect loop under `ECONNREFUSED` during continuous CAN traffic | **Fixed in M1:** exponential backoff with deterministic jitter (xorshift64), configurable via `reconnect_base_delay`, `reconnect_max_delay`, `reconnect_jitter_percent` in `uplink/reconnect_backoff`. Tested in `tests/uplink_tests.cpp`. |
| N-09 | Medium | Domain, protocol, and CLI edge cases: `Timestamp` precision drift between RAM and disk, `SequenceGenerator` wrap at `UINT64_MAX`, `sequence == 0` accepted in JSON, `source_address` dropped in J1939, silent `interface_name` truncation, reserved flags / `CONNACK` / `PUBLISH` checks in MQTT codec, `argc == 0`, `disconnect()` blocking up to 5 s, `keep_alive == 1s` becoming 0 s, `poll()` timeout truncation, and locale-dependent `istringstream` | **Fixed in M1:** `Reading` normalizes `Timestamp` to `floor<milliseconds>`; allocation-free, locale-independent `parse_iso8601_utc`; `SequenceGenerator::next()` throws `std::overflow_error`; `parse_journal_record` rejects `sequence == 0`; `DecodedSignal` preserves `source_address` with optional `source_address_filter`; `SocketCanReadingSource` validates `interface_name < IFNAMSIZ`; `mqtt_codec` validates reserved flags `0000`, `CONNACK` byte 2 `0x00`, and topic/`packet_id` in `PUBLISH`; `apps/dauercollect.cpp` guards `argc > 1 && argv != nullptr`; `MqttReadingPublisher` / `TcpTransport` caps `poll()` at `INT_MAX`, `disconnect()` at `min(operation_timeout, 250ms)`, and computes keep-alive in milliseconds (`500 ms` for `1 s`). Covered in `tests/domain_tests.cpp`, `serialization_tests.cpp`, `acquisition_tests.cpp`, `uplink_tests.cpp`, and `fuzz/`. |

## Environment, tooling, and process findings

### E-01 [High] VS Code clangd cannot find the standard library on this machine

The versioned `.clangd` hardcoded `--gcc-install-dir=/usr/lib/gcc/x86_64-linux-gnu/15`. On
this machine (CachyOS), GCC is 16 at `/usr/lib/gcc/x86_64-pc-linux-gnu/16`. The path does not
exist: the editor loses the stdlib and flags errors in every file. A machine-specific path in
a versioned file breaks every other environment. The portable fix is `--query-driver` (see
[06](06-environment.md)).

### E-02 [Medium] Two active IntelliSense engines

`ms-vscode.cpptools` and `llvm-vs-code-extensions.vscode-clangd` are installed together.
Without disabling cpptools IntelliSense in the workspace, both index the codebase, disagree on
diagnostics, and contend over the same files.

### E-03 [Medium] Git converts line endings and the repo lacks `.gitattributes`

`core.autocrlf=input` (global). When freezing the fuzzing work, git warned it would convert
CRLF to LF in seeds specifically testing CRLF handling. Without `.gitattributes`, binary
fixtures or deliberate CRLF inputs get silently altered on commit, changing what the test
actually verifies.

### E-04 [Medium] Toolchain divergence across host, ci-local, and CI

| Where | GCC | Clang | CMake |
|---|---|---|---|
| host (CachyOS) | 16.2 | 23.1 | 4.5 |
| CI (ubuntu-24.04) | 14 | 18 | runner version (3.31+) |
| `ci-local.sh` (ubuntu:24.04) | 14 | 18 | **3.28 from apt** |

`ci-local.sh` exists to eliminate divergence, yet used a different CMake than CI. Static gates
were well-pinned; compilers and CMake were not.

### E-05 [High] CI is rigorous on builds, not on failure paths or supply chain

What was missing, ordered by value:

- nothing exercised **failure**: full disk, `EIO`, slow/dropped network, wrong clock, bus
  overload. The only failure test was process `SIGKILL`;
- nothing measured **pressure**: throughput, memory, and latency under real bus load;
- no Valgrind, no coverage floor, no fuzz regression, no security analysis (CodeQL);
- no testing on the target architecture (aarch64);
- actions pinned by tag (`@v4`), not SHA; no `timeout-minutes` per job; PyPI wheels without
  hashes; no Dependabot for actions;
- `main` branch protection (required checks) was unverified in this diagnostic;
- `ci-local.sh` and `ci.yml` described jobs in two separate places -- divergence was only a
  matter of time.

### E-06 [Medium] Custom test harness lacks filtering, parallelism, and machine reports

The harness fits on one screen and runs every case, which is nice. However, it cannot filter
cases, does not emit JUnit/XML for CI failure annotations, and each suite is a monolithic
binary. Not urgent; becomes costly once fault-injection and load tests arrive.

### E-07 [Low] DDS is not yet installed in the environment

No DDS implementation is installed (Cyclone, Fast DDS, OpenDDS). An `idlc` binary exists in
`~/.local/bin` of unknown provenance -- verify before use, because the IDL compiler must match
the chosen DDS implementation and version.

### E-08 [Medium] Editor and static gate disagreed on clang-tidy (found during M0)

Measured with `clangd --check` across 5 files using the same compilation database:

| clangd | user config | diagnostics per file |
|---|---|---|
| 23 (system) | active | 6 to 13 |
| 23 (system) | absent | 0 to 8 |
| 21.1.6 (pinned) | absent | 0 in all -- matches `tidy` gate |

Two independent causes: (1) `~/.config/clangd/config.yaml` enabled `concurrency-*` and
`cppcoreguidelines-*` without the project's exclusions, and user config overrides `.clangd`;
(2) clangd 23 adds checks unknown to the CI's clang-tidy 21.1.6. The editor flagged what CI
approved -- the kind of mismatch that trains developers to ignore the editor.

Fix: `tools/setup-editor.sh` installs clangd 21.1.6 verified by hash into `build/editor-tools`,
and VS Code points to it (`clangd.path`). Cause (1) is personal configuration outside the
repository: owner decision.

### E-09 [Medium] User VS Code settings rewrote files and ran tests (found during M0)

Global VS Code user settings apply to every workspace, and this workspace's
`.vscode/settings.json` only overrode part of them. Measured on 2026-12-11:

| Source (user setting) | Effect in this repository |
|---|---|
| `formatOnSave` with markdownlint, JSON, YAML, ruff, and Dockerfile, plus `autoSave` on focus loss | saving rewrote tables across 21 docs, single-line presets, and manual alignment in `ci/checks/layers.py` -- unrequested diffs |
| TestMate enabled with `build*/**/*tests*`; CTest disabled in Test Explorer | discovery executed every binary with `--help`; the harness ignored arguments and ran the entire suite, including crash tests, across every `build/` |
| SonarLint without compilation database | 456 C++ rules beyond `.clang-tidy` and warnings on every opened file |
| markdownlint and hadolint with default rules | ~1600 warnings in docs (80-column limit, table style) and 3 in Dockerfile that no gate checks |

Outside user settings: `lcov.info` came from the container with `/tmp/work` paths so Coverage
Gutters never matched any file; `launch.json` debugged whatever stale binary happened to be on
disk.

Fix: the reference `.vscode/settings.json` ([06](06-environment.md), section 3.2) overrides
each of these, and every `launch` builds first. Genuine Markdown issues (bare URLs, code
fences without a language, overly long lines) were fixed in the docs.

## Frozen work

In `git stash` (`stash@{0}`, "congelado 2026-12-10"), to be re-evaluated after this phase and
the CI work: seven property-based fuzz targets with seed corpus, verification presets (strict
UBSan, hardening, Valgrind, coverage, libFuzzer), and the fixes for D-06 and D-07. None of it
was to land before the CI in [05](05-verification-and-ci.md) existed; it lands via PRs passing
through that CI.

In M1, the D-06 and D-07 fixes landed first with failing-before-fix regression tests, followed
by the fuzz targets and corpus integrated into CTest; hardening, Valgrind, and coverage had
already landed in M0.

## Synthesis

The critical findings share a single root cause: **V1.0 was designed and tested around the
happy path with isolated faults, not continuous failure and pressure as the normal operating
state.** The journal handles an isolated power cut carefully, yet the queue has no cap, the
backlog lives in RAM, compaction is quadratic, throughput is bound by RTT, acquisition stalls
whenever the network stalls, and sequence numbers depend on data that compaction deletes. Each
piece is correct in isolation; the system does not survive a bad week in the field. The target
architecture ([04](04-architecture.md)) starts from this observation.
