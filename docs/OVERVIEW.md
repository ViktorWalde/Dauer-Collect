# Technical Overview

Technical explanation of DauerCollect for readers who want to understand the project from
the inside: a new contributor, a reviewer, or an evaluator. It focuses on the stack,
structure, domain model, contracts, and design decisions. For data flow, specialist
decomposition, and layers in detail, see [ARCHITECTURE.md](ARCHITECTURE.md); to walk
through the project linearly -- which file acts at each step, which variable carries the
data, and who calls whom -- see [MAP.md](MAP.md). For the engineering specification suite
(diagnostics, requirements, failure model, CI/CD, and responsibilities), see
[engineering/README.md](engineering/README.md).

## What It Is

DauerCollect is a headless telemetry collector for agricultural machinery and equipment,
written in C++ for Linux. It reads CAN/J1939 frames, persists unsent readings locally, and
publishes them over MQTT when connectivity allows. In the field, internet outages,
unreachable brokers, and process restarts are the rule rather than the exception; that is
why the durable queue is the centerpiece.

The core (domain and application) has no knowledge of hardware, disk, network, or the
operating system. Those unstable boundaries enter through ports (interfaces) and adapters.

## Stack and Tooling

| Tool | Role |
|---|---|
| C++23 | language; strong types, `std::chrono`, `std::format`, `std::optional` |
| CMake + Ninja | build system and presets (`debug`, `debug-clang`, `debug-asan`, `debug-tidy`, `release`) |
| CTest | command-line test runner |
| clang-format | single formatting style (adapted LLVM, 100 columns); pinned version |
| clang-tidy | broad static analysis with warnings treated as errors; pinned version |
| clangd | live editor analysis; strict include-cleaner (IWYU) |
| sanitizers | `debug-asan` preset for runtime memory and undefined-behavior checks |
| GitHub Actions | identical pipeline on gcc and clang, plus sanitizers, static gates, real broker, and CD |
| systemd | service management with automatic restart, `StateDirectory`, and hardening |

Build philosophy: warnings are errors (`-Werror`) and analysis is strict by default. The
goal is that "it compiles" means "no hidden quality debt". The terminal is the source of
truth, not any specific IDE.

## Repository Map

```text
apps/                          application composition root (executable)
include/dauercollect/          public headers, by layer
  acquisition/                   ReadingSource port, J1939, CAN and simulated sources
  app/                           Collector (use case) and Config
  domain/                        Equipment, Spn, Reading, Timestamp, SequenceGenerator
  platform/                      logging, signals, CRC32, number scanning, POSIX error helpers
  queue/                         ReadingQueue port, in-memory queue, and journal queue
  serialization/                 MQTT payload and journal-record JSON
  uplink/                        ReadingPublisher port, MQTT codec, and publisher
src/                           implementation mirroring include/ (plus private specialists)
tests/                         one suite per layer, run via CTest
  support/                       custom test harness, fixtures, and temporary directory helper
scripts/                       vcan demo and end-to-end verification
packaging/                     systemd unit, atomic install scripts, and Debian maintainer scripts
docs/                          public documentation (this folder) and engineering/
.github/workflows/             CI, Nightly, Security, and Release (CD)
CMakeLists.txt, CMakePresets.json
.clang-format, .clang-tidy, .clangd, .editorconfig
```

Convention: file paths mirror namespaces. `include/dauercollect/uplink/x.hpp` declares
symbols in `dauercollect::uplink`.

## Domain Model

Small, explicit types, all immutable or strongly typed:

```mermaid
classDiagram
    class Equipment {
      -string fleet_
      -string id_
      +fleet() string
      +id() string
      +topic_name() string
    }
    class Spn {
      -uint32 value_
      +value() uint32
    }
    class Reading {
      -Equipment equipment_
      -Spn spn_
      -uint64 raw_value_
      -Timestamp timestamp_
      -uint64 sequence_
      +raw_value() uint64
      +timestamp() Timestamp
      +sequence() uint64
      +mqtt_topic() string
    }
    Reading o-- Equipment : contains
    Reading o-- Spn : contains
```

- `Equipment`: identity (fleet + equipment). Validated on construction against an allowlist
  (`[A-Za-z0-9._-]`). Invalid input throws `std::invalid_argument`. An allowlist is used
  rather than a denylist because `/` breaks the MQTT topic hierarchy, `+` and `#` are MQTT
  subscription wildcards, and quotes or control bytes would require escaping in JSON --
  three problems solved by a single rule at the domain boundary.
- `Spn`: strong identity for a J1939 Suspect Parameter Number. Prevents passing an
  arbitrary integer where an SPN is expected.
- `Reading`: immutable reading (equipment, SPN, raw value, acquisition timestamp
  normalized to milliseconds, sequence number). Raw values are never scaled; timestamps
  are never recomputed.
- `Timestamp`: domain alias for acquisition time, paired with `format_iso8601_utc` and
  `parse_iso8601_utc`. Exact round-tripping exists for the durable queue: restarting the
  process means reconstructing readings from disk, and a timestamp that did not round-trip
  identically would make replayed readings lie about when the machine took the measurement.
- `SequenceGenerator`: monotonic per-equipment sequence counter with `observe()` to raise
  the watermark from whatever the queue recovered, throwing `std::overflow_error` at
  `UINT64_MAX` instead of wrapping to zero.

## Ports and Adapters

The core depends on three interfaces (ports); concrete implementations (adapters) live at
the edges. Dependencies point inward (Dependency Inversion).

```mermaid
flowchart LR
    CAN[SocketCAN / J1939]
    Sim[Simulated source]
    Store[(Durable queue)]
    Broker[MQTT broker]

    Src["ReadingSource (port)"]
    App[Application]
    Q["ReadingQueue (port)"]
    Pub["ReadingPublisher (port)"]

    CAN --> Src
    Sim --> Src
    Src --> App
    App --> Q
    Q -.-> Store
    App --> Pub
    Pub --> Broker
```

- `ReadingSource`: returns the next reading, if any (`std::optional<Reading>`), and
  reports whether buffered or socket data is still pending (`has_pending_data()`).
  Implemented by `SocketCanReadingSource` (non-blocking raw CAN socket) and
  `SimulatedReadingSource` (fixed frames, deterministic).
- `ReadingQueue`: holds pending readings; separates `peek` (inspect) from `ack` (remove).
  It is the source of truth for what remains to be published. Implemented by
  `InMemoryReadingQueue` and `JournalReadingQueue`.
- `ReadingPublisher`: attempts to publish and reports success (`bool`). An offline broker
  is a failure return, never a process crash. Implemented by `MqttReadingPublisher`.

Ports are polymorphic base classes with deleted copy/move operations (preventing slicing)
and virtual destructors.

## Flow Summary

Source -> Application -> persist to queue -> peek pending -> publish -> only then `ack`
the queue. Acknowledging only after broker confirmation is what guarantees no accepted
reading is lost. Details and sequence diagram are in [ARCHITECTURE.md](ARCHITECTURE.md).

MQTT contract: topic `dauer/{fleet}/{equipment}`, QoS 1, JSON payload containing `spn`,
`raw_value`, `timestamp` (ISO 8601 UTC, milliseconds), and `sequence`.

## Two Dependencies This Project Chose Not to Take

**The kernel `can-j1939` stack.** It would provide multi-frame transport and address
claiming, which a collector of 8-byte broadcast PGNs does not use. In exchange, it would
hide converting a 29-bit identifier into a PGN and extracting SPNs -- the exact parts
worth demonstrating here. `acquisition/j1939.hpp` performs this in pure code with no
sockets, making the entire decoder testable without network interfaces or privileges.

**A third-party MQTT library.** A collector only publishes: it does not subscribe to
topics or receive application messages. That reduces the required protocol to CONNECT,
PUBLISH, PUBACK, PINGREQ/PINGRESP, and DISCONNECT. `uplink/mqtt_codec.hpp` encodes and
decodes those packets byte by byte without sockets, while `MqttReadingPublisher`
orchestrates the TCP transport, jittered reconnect backoff, and keep-alive -- invoked by
the main loop on idle cycles so a quiet CAN bus does not cause the broker to drop the
connection. The risk of this choice -- misreading the specification and writing tests
that agree with the same mistake -- is covered by a CI job that publishes against a real
Mosquitto broker.

The build remains dependency-free: `cmake --workflow --preset debug` on a clean machine
with a C++23 compiler and Ninja configures, builds, tests, and runs everything.

## Build, Tests, and Quality

```bash
# configure + build + tests
cmake --workflow --preset debug
./build/debug/dauercollect_app

# with sanitizers
cmake --workflow --preset debug-asan

# everything, including static gates
cmake --workflow --preset gates
```

A change is considered ready when the build (`-Werror`), tests, `check-format`, and `tidy`
all pass, and the editor (`clangd`) reports no missing or unused includes. Tests are
deterministic: they use fixed timestamps, never `now()`, and do not depend on real
hardware.

Test suites are separated by layer (`domain`, `serialization`, `queue`, `acquisition`,
`uplink`, `app`), one executable per suite: a failure identifies the layer before anyone
opens the log, and `ctest -L` runs only the relevant slice during development. Alongside
them is a dedicated integration test, `crash_safety_tests`, which spawns a process, kills
it with `SIGKILL` mid-write at four different points, and verifies that every confirmed
reading comes back from disk in order with identical content. That proves durability
against process crashes; `fsync` extends the guarantee to power loss, which no software
test can simulate.

Three decisions make these gates actually reject bad code instead of merely looking
strict:

- `clang-tidy` runs with `WarningsAsErrors: '*'`, and `HeaderFilterRegex` matches absolute
  paths -- with a regex anchored at `^include/`, every warning inside headers would be
  silently dropped;
- the sanitizer preset passes `-fno-sanitize-recover=all`, because by default UBSan prints
  a diagnostic and still lets the process exit with code 0, causing CTest to report PASS
  even after detecting undefined behavior;
- `clang-format` and `clang-tidy` are version-pinned in CI, otherwise the same file passes
  on one machine and fails on another.

The test harness (`tests/support/test_harness.hpp`) is custom and fits on a single screen.
It runs every test case even after a failure, reports each failed assertion with file and
line (`std::source_location`), turns uncaught exceptions into test failures, and returns
the exit status from `main` -- never calling `std::exit`, so destructors run and the
sanitizer preset inspects a clean shutdown.

## Coding Conventions

- `#pragma once` in every header; every header must be self-contained.
- Include-what-you-use: include the header for every symbol used directly, never relying
  on transitive includes.
- Trailing return type (`auto f() -> T`) as the standard style.
- Naming: `snake_case` for variables/functions/files; `PascalCase` for types; trailing `_`
  on private data members; boolean names phrased as questions (`is_empty`,
  `publish_succeeded`).
- No `using namespace` in headers; no Linux/MQTT/disk/JSON dependencies in `domain`.

## Design Decisions

- Strong types instead of raw primitives: the compiler becomes part of validation.
- Collected values stay raw: scaling and units are the consumer's responsibility.
- Timestamps represent acquisition time, not publication time.
- At-least-once delivery with sequence-based deduplication: duplicates are acceptable;
  data loss is not.
- Ports only at genuinely unstable boundaries (hardware, disk, network); no ceremonial
  abstractions.

## Status and Next Steps

**V1.0 (MVP) is complete.** The full path works: SocketCAN/J1939 -> durable queue -> MQTT
QoS 1 with keep-alive, journald logging, signal handling, systemd unit, and reproducible
CD packaging. The record of what was actually exercised, and how, is in
[MAP.md](MAP.md#12-what-was-exercised-in-this-version). CI covers gcc, clang, sanitizers,
hardened builds, Valgrind, coverage, both static gates, the `SIGKILL` crash-safety test,
and publishing against a real broker.

Next, in order of value: a bounded-journal policy backed by field measurements; a Go MQTT
consumer (exercising the contract from the other side); multiple equipments per process
with one queue per identity; metrics and observability; and DauerSim as a richer frame
source.
