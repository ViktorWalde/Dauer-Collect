# DauerCollect

[![CI](https://github.com/ViktorWalde/Dauer-Collect/actions/workflows/ci.yml/badge.svg)](https://github.com/ViktorWalde/Dauer-Collect/actions/workflows/ci.yml)

DauerCollect is a telemetry collector for agricultural machinery on Linux.

The core idea is straightforward: read CAN/J1939 data, store locally everything that has
not yet been sent, and publish over MQTT when the network allows. In the field, internet
outages, unreachable brokers, and process restarts are not edge cases; they are the core
problem. That is why the durable queue is the centerpiece of the project.

**Status: V1.0 (MVP).** The full path works end to end -- from CAN bus to MQTT broker,
with a durable queue in between -- and CI verifies it on every commit, including killing
the process with `SIGKILL` mid-write to prove that nothing confirmed is lost.

## What This Project Exercises

- Modern C++ with a strict build.
- Domain modeling with small, explicit types.
- Separation between domain, application, and adapters.
- Local persistence before network I/O.
- SocketCAN/J1939, MQTT, systemd, and observability on Linux.
- Reproducible development without relying on any IDE.

## Foundational Decisions

- The domain operates on `Equipment`, `Spn`, and `Reading`.
- Collected values stay raw; scaling and units belong to downstream consumers or future
  layers.
- Timestamps belong to the moment of acquisition, not the moment of publication.
- MQTT uses at-least-once delivery; duplicates are deduplicated by sequence number.
- Hardware, disk, network, and Linux concerns enter through adapters.

Two decisions stand out because they intentionally avoid the shortest path:

- **Raw CAN instead of the kernel `can-j1939` stack.** The kernel stack would handle
  multi-frame transport and addressing, which this collector does not need for 8-byte
  broadcast PGNs. In return, it would hide the exact parts worth understanding and
  demonstrating: how the 29-bit identifier becomes a PGN and how SPNs are extracted from
  the payload bytes.
- **Custom MQTT client instead of a third-party library.** A collector only publishes --
  it does not subscribe or receive application messages. That narrows the required
  protocol to CONNECT, PUBLISH, PUBACK, PINGREQ, and DISCONNECT: small enough to
  implement and test byte by byte, with zero external build dependencies. CI publishes
  against a real Mosquitto broker, because codec unit tests only prove that the bytes
  match the specification *as this project read it*.

## Architecture at a Glance

Data flow from machine to broker. The core depends on ports (interfaces); hardware, disk,
and network enter through adapters at the edges.

```mermaid
flowchart TD
    CAN[SocketCAN / J1939] --> Src["ReadingSource (port)"]
    Sim[Simulated source] --> Src
    Src --> App[Application: Collector]
    App --> Q["ReadingQueue (port)"]
    Q -.-> Store[(On-disk journal)]
    App --> Pub["ReadingPublisher (port)"]
    Pub --> Broker[MQTT broker QoS 1]
```

Domain model (immutable, strong types):

```mermaid
classDiagram
    class Equipment {
      +fleet() string
      +id() string
      +topic_name() string
    }
    class Spn {
      +value() uint32
    }
    class Reading {
      +raw_value() uint64
      +timestamp() Timestamp
      +sequence() uint64
      +mqtt_topic() string
    }
    Reading o-- Equipment
    Reading o-- Spn
```

Documentation, ordered by depth:

| Document | Purpose |
|---|---|
| [docs/OVERVIEW.md](docs/OVERVIEW.md) | technical overview: stack, domain, contracts, and decisions |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | layers, specialist/orchestrator structure, journal format, MQTT contract, and invariants |
| [docs/MAP.md](docs/MAP.md) | linear reference map: which file acts at each step, which variable holds state, and who calls whom |
| [docs/ARCHITECTURE_MAP.md](docs/ARCHITECTURE_MAP.md) | auto-generated file-by-file responsibility inventory and Mermaid dependency graphs |
| [docs/engineering/README.md](docs/engineering/README.md) | engineering suite: diagnostics, requirements, failure model, architecture, CI/CD, environment, layout, and responsibilities |

## Ecosystem

This repository also hosts **DauerSim** (under [`DauerSim/`](DauerSim/README.md)), a
sister product: a deterministic headless simulator that produces CAN/J1939 telemetry over
SocketCAN/vcan. They are separate processes with no internal coupling; the collector does
not depend on it. For V1.0, the test bench uses `vcan` + `cansend` directly
([`scripts/vcan-demo.sh`](scripts/vcan-demo.sh)); DauerSim is a later phase.

## Current Status

| Area | Status |
|---|---|
| CMake, presets, and CTest | ready |
| clang-format, clang-tidy, and clangd (strict IWYU) | ready |
| CI (gcc, clang, sanitizers, Valgrind, coverage, fuzz, and real broker) | ready |
| CD / reproducible packaging (`.deb`, `.tar.gz`, `SHA256SUMS`, `amd64` and `arm64`) | ready |
| Domain (`Equipment`, `Spn`, `Reading`) with tests | ready |
| UTC timestamp (ISO 8601, ms) with exact round-trip | ready |
| JSON serialization (MQTT payload and queue record) | ready |
| Per-equipment sequence numbering with restart recovery (`D-01`) | ready |
| In-memory queue | ready |
| Durable queue (journal + CRC + `S` watermark + `.lock` + atomic compaction, `D-01`/`D-09`/`N-06`) | ready |
| Pipeline use case (`Collector`) | ready |
| Deterministic simulated acquisition | ready |
| SocketCAN/J1939 (raw CAN, `CAN_RAW_FILTER`, `SO_TIMESTAMPNS`, SA filter, `N-02`/`N-03`/`N-09`) | ready |
| MQTT 3.1.1 QoS 1 (custom client, incoming packet cap, jittered backoff, keep-alive, `N-01`/`N-04`/`N-08`/`N-09`) | ready |
| journald logging, signal handling, and systemd unit | ready |
| In-flight `SIGKILL` crash-safety test | ready |
| Size/age bound for the journal | **known V1.0 limitation** |
| Metrics/Prometheus, dashboard | out of V1.0 scope |
| Go MQTT consumer | next phase |

## Layout

```text
apps/                         executable composition root
include/dauercollect/         public headers, by layer
  acquisition/                  port, J1939 decoding, sources
  app/                          use case and configuration
  domain/                       Equipment, Spn, Reading, Timestamp, sequences
  platform/                     logging, signals, CRC32, POSIX utilities
  queue/                        port and both queue implementations
  serialization/                payload and journal-record JSON
  uplink/                       port, MQTT codec, and publisher
src/                          implementation mirroring include/ (plus private specialists)
tests/                        one test suite per layer, run via CTest
tests/support/                custom test harness and fixtures
scripts/                      vcan demo and end-to-end verification
packaging/                    systemd unit, atomic install scripts, and .deb maintainer scripts
docs/                         public documentation and engineering suite
.github/workflows/            CI, Nightly, Security, and Release (CD)
```

## Build

Requirements:

- CMake 3.25+
- Ninja
- C++23 compiler
- clang-format and clang-tidy 19 or newer, for the static gates

Zero external dependencies: the build downloads nothing. Both the MQTT client and J1939
decoding live in this repository rather than third-party libraries.

Debian 13 (trixie) already ships recent enough versions -- GCC 14, clang 19, and CMake
3.31:

```bash
sudo apt install build-essential cmake ninja-build clang clang-format clang-tidy
sudo apt install can-utils mosquitto-clients   # only for the scripts/ test bench
```

The oldest verified toolchain is GCC 14 / clang 18, which is what CI runs. On Ubuntu
24.04 the default `g++` is 13 and is untested; install `g++-14` and configure it as the
alternative, just as CI does.

Configure, build, and test in one command (workflow preset):

```bash
cmake --workflow --preset debug
./build/debug/dauercollect_app --help
```

If you prefer running each step individually, the component presets still work:

```bash
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Other workflows: `debug-clang` (same build under clang, to catch compiler divergence),
`debug-asan` (AddressSanitizer + UndefinedBehaviorSanitizer), and `release`.

Routine before closing a change -- build, tests, and both static gates:

```bash
cmake --workflow --preset gates
```

### Local CI and GitHub Actions: The Same Entry Point

Every CI job is a script in [`ci/jobs/`](ci/jobs), executed inside the container image
defined in [`ci/image/Dockerfile`](ci/image/Dockerfile): Ubuntu 24.04 pinned by digest,
apt packages pinned to a dated snapshot (GCC 14, clang 18, CMake, Valgrind, cppcheck),
and static tools pinned by version and hash. GitHub Actions simply builds that image and
invokes [`ci/run-local.sh`](ci/run-local.sh) -- the exact same command that runs locally.
There is no "passes locally, fails in CI" caused by toolchain or step drift.

```bash
ci/run-local.sh quick            # static + gcc debug: run before each push
ci/run-local.sh pr               # exact PR check set
ci/run-local.sh package          # build and validate .deb, .tar.gz, and SHA256SUMS in the CI image
ci/run-local.sh asan valgrind    # individual jobs
```

Jobs: `static` (clang-format, clang-tidy, cppcheck, layer rules, architecture graph,
shellcheck, actionlint), `gcc-debug`, `clang-debug`, `gcc-release`, `asan`, `hardened`
(libstdc++ debug mode + FORTIFY), `valgrind`, `coverage` (floor in
`ci/coverage-floor.txt`, which only moves up), `mqtt` (contract test against Mosquitto),
`package` (Release build + tests + `.deb` and `.tar.gz` + smoke test + `SHA256SUMS`), and
nightly `flaky`. On GitHub Actions, `gcc-debug` and packaging also run on an `arm64`
runner matching the target hardware architecture.

Jobs run concurrently within a single resource budget that adapts to the host machine: at
least 80% of CPUs plus whatever else is idle, and available RAM minus a reserve for the
rest of the system. Locally, ccache and a clang-tidy verdict cache speed up turnaround; on
GitHub Actions and in `nightly`, both caches are disabled. Details are in
[docs/engineering/05-verification-and-ci.md](docs/engineering/05-verification-and-ci.md).

Only Docker is required on the host. The source tree enters the container via tar, without
`build/` or `.git/`; reports (JUnit, coverage) are written to `build/ci-out/<job>`.
`scripts/ci-local.sh` remains available as a shortcut with the legacy job names.

Optional git hooks are versioned under `tools/hooks/`: `tools/install-hooks.sh` installs a
`pre-commit` hook that checks formatting on staged files and a `pre-push` hook that runs
`ci/run-local.sh quick`.

## Running

With no arguments, the collector starts with the simulated source and a broker at
`127.0.0.1:1883`:

```bash
./build/debug/dauercollect_app
```

Against a real broker, with an on-disk queue and a CAN bus:

```bash
./build/debug/dauercollect_app \
  --source socketcan --can-interface can0 \
  --fleet fazenda-norte --equipment colheitadeira-01 \
  --journal /var/lib/dauercollect/queue.journal \
  --broker-host broker.example.com
```

`--help` lists all options with their defaults.

### Full Hardware-Free Test Bench

```bash
sudo scripts/vcan-demo.sh setup   # creates vcan0 (once per boot)
scripts/vcan-demo.sh run          # containerized broker, real J1939 frames, live collection
scripts/vcan-demo.sh offline      # broker goes down mid-run; backlog drains when it returns
```

The `offline` mode is the demonstration that matters: the broker goes offline, the queue
grows on disk, the process keeps collecting, and when the network returns the backlog
drains **in order**, with zero data loss.

With one caveat that V1.0 does not resolve: the queue is **unbounded**. An unreachable
broker for long enough will fill the disk, and the collector exits rather than dropping
data. Why this remains open and what the plausible designs are are documented in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md#known-limitation-the-queue-is-unbounded).

To verify only the uplink against an existing broker:

```bash
scripts/mqtt-e2e-check.sh 127.0.0.1 1883
```

### Running as a Service and Continuous Delivery (CD)

[`packaging/dauercollect.service`](packaging/dauercollect.service) provides the systemd
unit, with `Restart=always`, `StateDirectory`, and sandboxing (`DynamicUser`,
`ProtectSystem`, syscall filtering). Logs go to stderr with a priority prefix, so
`journalctl -u dauercollect -p warning` works with no external logging library.

The [`.github/workflows/release.yml`](.github/workflows/release.yml) workflow implements
continuous delivery (CD) for `amd64` and `arm64` (Raspberry Pi Zero 2 W):

- triggered by a SemVer tag (`vX.Y.Z` or `vX.Y.Z-rc.N`) on a commit reachable from `main`,
  or by `workflow_dispatch` (dry-run mode by default, without publishing a release);
- runs all CI gates before packaging, builds reproducible `.deb` and `.tar.gz` artifacts
  via [`ci/jobs/package.sh`](ci/jobs/package.sh) (same local command:
  `ci/run-local.sh package`), smoke-tests the artifacts, consolidates `SHA256SUMS`, and
  publishes the GitHub Release.

Installing from a published release:

```bash
sha256sum -c SHA256SUMS
# Debian / Ubuntu / Raspberry Pi OS:
sudo apt install ./dauercollect_<version>_arm64.deb
# Or portable tarball (.tar.gz), with atomic swap and preservation of local unit overrides:
tar -xzf dauercollect-<version>-linux-arm64.tar.gz
sudo dauercollect-<version>-linux-arm64/share/dauercollect/install.sh
```

Delivery pipeline, packaging, and rollback details are in
[docs/engineering/05-verification-and-ci.md](docs/engineering/05-verification-and-ci.md).

## Tests

```bash
ctest --preset debug              # everything
ctest --preset debug -L unit      # unit suites only
ctest --preset debug -L integration  # crash-safety test only
```

The durability test (`crash_safety_tests`) spawns a child process that writes to the
journal, kills it with `SIGKILL` mid-write at four different points, and verifies that
every previously confirmed reading comes back from disk in order and with identical
content. It runs in CI, including under sanitizers.

### Static Tool Versions

`clang-format` 18 breaks trailing return types differently from 19+, so the same file can
pass on one machine and fail on another. `clang-tidy` runs with `WarningsAsErrors` enabled
and gains new checks on every release, with the same effect. CI pins both versions (see
[`ci/image/static-tools.txt`](ci/image/static-tools.txt)); locally, use the same major
series:

```bash
sudo apt-get install -y clang-format clang-tidy   # if your distro already ships 19+
```

When the distro ships older packages, the exact alternative is the PyPI wheels that CI
uses:

```bash
python3 -m venv ~/.static-tools
~/.static-tools/bin/pip install clang-format==21.1.8 clang-tidy==21.1.6
export PATH="$HOME/.static-tools/bin:$PATH"
```

Without these tools on `PATH`, the project still builds and passes tests; the `format`,
`check-format`, and `tidy` targets fail loudly with instructions on what to install rather
than disappearing silently.

## IDE

The project does not depend on CLion, VS Code, or any specific editor. CMake is the source
of truth. CLion should open the project directly via `CMakeLists.txt`; `clangd` reads
`build/debug/compile_commands.json` once the `debug` preset has been configured.

## Parallel Research

[docs/HARDWARE_RESEARCH.md](docs/HARDWARE_RESEARCH.md) records a separate evaluation of
low-cost hardware for small-scale producers. It does not change the current SPN/J1939
domain; any premise change requires an explicit decision.

## License

Not yet defined. Before publishing as open source, choose and commit an explicit license.
