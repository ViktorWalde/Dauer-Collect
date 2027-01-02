# 08 -- Separation of Responsibilities

The owner's method for dividing code by responsibility, adapted to DauerCollect. Where the
method aligns with existing rules ([04](04-architecture.md), [07](07-directory-structure.md),
gates in [05](05-verification-and-ci.md)), it gives them explicit names and automated
enforcement. Where it diverges, section 6 records how the project resolves the difference and
why.

One overarching goal: **architectural mistakes must fail an automated check**, not rely on
human memory. A rule without an enforcement mechanism is a wish; section 3 states, rule by
rule, which mechanism enforces it and its current status.

## 1. Vocabulary in this project

| Method level | Today (V1.0 / M1) | Target |
|---|---|---|
| Process | one: `dauercollect` | three: `dc-acquire`, `dc-store`, `dc-uplink`, linked via bus (M5) |
| Component | layer: `include/dauercollect/<layer>/` + `src/<layer>/`, currently in one CMake target `dauercollect` | one CMake target per layer (section 4) |
| File | `.hpp`/`.cpp` pair of the same architectural unit | same |
| Item | class, function, constant | same |
| Composition root | `apps/dauercollect.cpp` | one `main` per process under `apps/` |

A `.hpp`/`.cpp` pair counts as **one** architectural unit: both share a single responsibility,
and the `.cpp` exists only because C++ separates declaration from definition.

## 2. Principles applied

### 2.1 Responsibility is a hidden decision, not line count

Each unit hides a decision that can change, and that decision is its sole reason to change
(Parnas, 1972). A 150-line file can mix three concerns; a 450-line file can own one.
Responsibility splits files, never raw line count. Size limits apply per function, measured
by cognitive complexity.

Every production `.hpp` and `.cpp` file now declares its responsibility in a standardized
five-field header enforced by `ci/checks/layers.py` (section 2.9).

### 2.2 Dependencies flow strictly downward, with zero cycles

Each component has a **rank** and may only depend on strictly lower ranks. With every edge
descending, cycles are impossible by construction -- including cycles tests would never catch.
This is the rule from [07](07-directory-structure.md) section 2 written numerically, enforced
on every PR by `ci/checks/layers.py` and rendered automatically in
[docs/ARCHITECTURE_MAP.md](../ARCHITECTURE_MAP.md):

| Rank | Component | Direct includes |
|---|---|---|
| 0 | `domain` | stdlib only (no OS headers) |
| 0 | `platform` | stdlib and OS headers |
| 1 | `serialization` | `domain`, `platform/number_scanning` (no OS headers) |
| 1 | `acquisition` | `domain`, `platform`, OS headers |
| 2 | `queue` | `domain`, `serialization`, `platform`, OS headers |
| 2 | `uplink` | `domain`, `serialization`, `platform`, OS headers |
| 3 | `app` | `domain`, `platform/number_scanning`, and ports only (`acquisition/reading_source`, `queue/reading_queue`, `uplink/reading_publisher`); no OS headers |
| 4 | `apps/` | everything; sole place that knows concrete adapters |

Same-rank layers never depend on each other: `queue` and `uplink` are siblings and never
include one another. Future components (`timebase`, `store`, `bus`, `health`) receive ranks
when introduced; the rules in [07](07-directory-structure.md) already form a DAG.

CMake alone does not enforce this (it accepts cyclic links between static libraries).
`ci/checks/layers.py` enforces layer ranks, private-header isolation, and full file-level DAG
acyclicity on every PR (section 3).

### 2.3 The same rule at every level

Process -> component -> file -> item: upper layers call lower layers, never the reverse.

- **Across processes** (M5): only over the bus, carrying owner facts (P8, P9).
- **Across components**: strictly descending rank.
- **Within a component**: the orchestrator includes its private specialists; specialists never
  include their orchestrator, and `layers.py` verifies the full file-level include graph is
  acyclic.

### 2.4 Every fact has a single owner

There is no UI here; the owner of a fact is whoever makes it durable or publishes it. That is
principle P6 ("durable state has a single owner"). Defect D-01 showed what happens when a
fact -- the last issued sequence number -- lacks a durable owner. The placement test still
holds: if a CLI utility (inspecting the queue, replaying the journal) would need a rule, that
rule belongs in the component, not in `main`.

### 2.5 Ports and adapters

This is principle P10. The core declares what it needs from the outside world as a port; the
real adapter lives at the edge; each port has **one test double**, shared by tests and kept
outside production binaries.

| Port | Today | Real adapter | Test double |
|---|---|---|---|
| `acquisition::ReadingSource` | exists | `socketcan_reading_source` | local to `app_tests.cpp` |
| `queue::ReadingQueue` | exists | `journal_reading_queue` | `in_memory_reading_queue`, **currently inside the product library** |
| `uplink::ReadingPublisher` | exists | `mqtt_reading_publisher` | local to `app_tests.cpp` |
| monotonic clock | not yet; `reconnect_backoff`, `tcp_transport`, and `simulated_reading_source` call `steady_clock` directly | -- | -- |
| wall clock | not yet; `socketcan_reading_source` falls back to `system_clock::now()` | -- | -- |
| bus | M4 | `bus/inproc`, `bus/dds` (M5) | `bus/inproc` |

Three remaining gaps relative to the target method:

- Ports currently live alongside their concrete adapter headers in `include/dauercollect/<layer>/`,
  while private specialist headers are already isolated under `src/<layer>/`.
- `ScriptedSource` and `ControllablePublisher` live inside `app_tests.cpp`. Once a second test
  suite needs them, they move up to `tests/support/`.
- `InMemoryReadingQueue` is compiled into the production library. Its header justifies this
  for diskless bench runs, though today only tests link it (`apps/` does not). Under the
  method it moves to a `*_testing` target. Open owner decision in section 7.

Time in tests advances only via a fake clock: no test relies on `sleep`. Section 6 explains
when the clock port is introduced.

### 2.6 One composition root

Only `apps/` instantiates concrete adapters and wires ports together. No other code constructs
its own infrastructure. `ci/checks/layers.py` enforces this for the core: `app` cannot include
any concrete adapter or OS header.

### 2.7 Extension over editing

New behavior enters as a new implementation of a port without editing existing specialists. A
port is introduced on its second user, never speculatively; a deterministic test double counts
as a second user because P10 mandates deterministic testing.

Virtual dispatch has a cost. Avoid ports on per-byte hot paths. Our hottest path is per CAN
frame; its true cost comes from M2 bench measurements (RNF-90), not guesses.

### 2.8 File roles and completed god-file decomposition

Production units carry one of five explicit roles (`port | specialist | coordinator |
orchestrator | composition root`):

| Role | Does | Does not do |
|---|---|---|
| `port` | defines an abstract boundary interface owned by a layer | depend on OS, transport, or concrete adapters |
| `specialist` | owns one hidden decision; changes only when that decision changes | orchestrate peers above it |
| `coordinator` | drives a sub-context: invokes specialists, passes results, decides ordering | own low-level computation belonging to a specialist |
| `orchestrator` | drives an entire adapter or component; implements the public port entry point | duplicate specialist I/O or protocol logic |
| `composition root` | wires concrete adapters into ports and transfers control (`apps/`) | implement domain or adapter business logic |

- No file calls upward to whoever orchestrates it; results flow back via return values.
- Each orchestrator/coordinator drives 3 to 5 files **[provisional]** (working-memory
  hypothesis, Cowan 2001, to be measured per section 5). Above 5, group into a coordinator
  subdirectory.
- An orchestrator directly driving every specialist becomes a god-file.

**God-file splits implemented in M1:** all three monolithic V1.0 adapters have been decomposed
into single-responsibility private specialists under `src/<layer>/` orchestrated by a thin
adapter implementing the public port:

- **Durable Queue (`queue/`):**
  - `queue/journal_format` (`src/queue/journal_format.hpp/.cpp`, private specialist) -- line
    codec (`R`, `A`, `S`), CRC framing, and record parsing/formatting;
  - `queue/journal_file` (`src/queue/journal_file.hpp/.cpp`, private specialist) -- POSIX
    descriptor lifecycle, exclusive `.lock` (`flock`), atomic compaction (`fsync` + `rename` +
    dir `fsync`), and tail truncation;
  - `queue/journal_reading_queue` (orchestrator) -- implements `queue::ReadingQueue` by
    coordinating `journal_format` and `journal_file`.
- **MQTT Uplink (`uplink/`):**
  - `uplink/reconnect_backoff` (`src/uplink/reconnect_backoff.hpp/.cpp`, private specialist) --
    exponential reconnect delay with deterministic xorshift64 jitter;
  - `uplink/tcp_transport` (`src/uplink/tcp_transport.hpp/.cpp`, private specialist) --
    POSIX non-blocking TCP connection, multi-candidate `addrinfo` deadline budgeting, and
    bounded `poll()` read/write I/O;
  - `uplink/mqtt_codec` (public specialist) -- pure MQTT 3.1.1 packet encoding/decoding;
  - `uplink/mqtt_reading_publisher` (orchestrator) -- implements `uplink::ReadingPublisher` by
    coordinating `reconnect_backoff`, `tcp_transport`, and `mqtt_codec`.
- **SocketCAN Acquisition (`acquisition/`):**
  - `acquisition/socketcan_io` (`src/acquisition/socketcan_io.hpp/.cpp`, private specialist) --
    raw SocketCAN opening, `CAN_RAW_FILTER` installation, `SO_TIMESTAMPNS` `recvmsg()` reads,
    and readiness polling;
  - `acquisition/j1939` (public specialist) -- J1939 CAN ID and SPN decoding;
  - `acquisition/socketcan_reading_source` (orchestrator) -- implements
    `acquisition::ReadingSource` by coordinating `socketcan_io` and `j1939`.

Private specialist headers live strictly inside `src/<layer>/` and are never exposed under
`include/dauercollect/`. `ci/checks/layers.py` rejects any cross-layer include of a private
header and blocks tests/fuzzers from bypassing public headers into `src/`.

### 2.9 Every file declares what it is

Every production `.hpp` and `.cpp` file (`include/`, `src/`, `apps/`) carries a standardized
five-field header in its top 25 lines, enforced on every PR by `ci/checks/layers.py`:

```cpp
/// Responsibility: <one concise sentence naming the hidden decision>
/// Role: port | specialist | coordinator | orchestrator | composition root
/// Orchestrated by: <orchestrating unit or external caller>
/// Criticality: data, availability  [provisional]
/// Documented in: docs/engineering/<doc>.md, section <n>
```

Criticality levels, tied directly to the V1.0 invariants ([ARCHITECTURE.md](../ARCHITECTURE.md)):

| Level | A defect can | In DauerCollect |
|---|---|---|
| `data` | lose or corrupt data | accepted reading vanishes or mutates: invariants 1, 2, 3, and 5 |
| `security` | cross a trust boundary | MQTT credentials, CAN frames, journal read from disk, TLS (M6) |
| `availability` | crash or wedge the process | invariant 4 and P1 |
| `degraded` | degrade behavior without data loss | logging, metrics, performance |

Criticality ultimately comes from measurement, not intuition: enumerate possible defects in a
file and see which survive the compiler and tests. Until mutation testing runs in CI,
criticality remains marked `[provisional]`, in the same sense as provisional numbers in
[02](02-requirements.md).

### 2.10 Automated architecture graphs generated from code

- **Layer rank graph, intra-component specialist/orchestrator Mermaid graphs, and full
  file-by-file responsibility inventory:** generated directly from the real C++ `#include`
  graph and 5-field metadata headers by `ci/checks/architecture_graph.py --write` into
  [docs/ARCHITECTURE_MAP.md](../ARCHITECTURE_MAP.md).
- **CI drift enforcement:** `ci/jobs/static.sh` runs `ci/checks/architecture_graph.py --check`
  on every PR, failing the static gate whenever the code's include graph or responsibility
  headers diverge from [docs/ARCHITECTURE_MAP.md](../ARCHITECTURE_MAP.md).
- **Item-level graphs** inside a specialist require AST extraction and remain deferred until
  tooling is warranted.
- **Narrative file map and behavioral sequence flows** remain hand-maintained in
  [docs/MAP.md](../MAP.md) because explaining intent requires human judgment.

### 2.11 Code review judges responsibility

Five criteria checked on every PR:

1. Every item serves the `Responsibility` sentence in the header.
2. The sentence names one concern. An "and" joining two concerns that change for different
   reasons belongs in two files.
3. Items form one cohesive group. Disjoint groups that never call each other are separate
   responsibilities.
4. Changes outside the stated responsibility stand out immediately in the diff.
5. The declared `Role` remains accurate.

No numeric threshold replaces semantic judgment. Tools surface signals; review decides.

### 2.12 Guarding against over-engineering

- Components, directories, and ports appear only when the first code needs them; nothing is
  created empty (rule from [07](07-directory-structure.md)).
- Two components that always change together should merge. Commit history is the signal: files
  appearing together in nearly every commit.

## 3. Enforcement ladder, rule by rule

Order of preference: (1) enforced by the compiler by construction; (2) automated structural
check in CI, proven by mutation (a deliberate violation must fail); (3) written review
criterion.

| Rule | Mechanism | Status today |
|---|---|---|
| Warnings are errors | `-Werror` (`cmake/Warnings.cmake`); pinned clang-tidy with `WarningsAsErrors: '*'` | **enforced** (M0) |
| Descending dependencies & acyclic file DAG | `ci/checks/layers.py` in `static` job (covers `include/`, `src/`, `apps/`, `tests/`, `fuzz/`) | **enforced** (M0/M1); mutation self-tests still to add |
| No cycles between CMake targets | target rank property verified at configure time | **deferred**: single library target today |
| Private specialists hidden from other layers | private headers in `src/<layer>/`, cross-layer and test/fuzz leaks blocked by `ci/checks/layers.py` | **enforced** (M1) |
| Test doubles outside product binary | `*_testing` target never linked by product binaries | **partial**: `ScriptedSource` and `ControllablePublisher` live in test `.cpp`; `InMemoryReadingQueue` still in product library |
| Single composition root | `layers.py`: `app` includes neither concrete adapters nor OS headers | **enforced** for core |
| Forbidden system calls outside edges (`fork`, `exec`, `thread`, sockets) | OS headers banned in `domain`, `serialization`, `app` (`layers.py`) | **partial**: edge layers do not restrict individual syscalls |
| Dead code | `-Wunused-function` on internal-linkage items | **enforced** when helpers stay in anonymous namespaces (review) |
| Function size by cognitive complexity | `readability-function-cognitive-complexity` | **disabled** in `.clang-tidy` |
| Five-field responsibility header | `ci/checks/layers.py` validates presence of all 5 fields and `VALID_ROLES` across all production `.hpp`/`.cpp` files | **enforced** (M1) |
| Generated Mermaid dependency graphs & inventory | `ci/checks/architecture_graph.py --check` verifies `docs/ARCHITECTURE_MAP.md` in `static` job | **enforced** (M1) |
| Measured criticality | mutation testing | **not yet** |
| 3 to 5 files per orchestrator | review + measurement | **review**, no long-term telemetry yet |

## 4. C++23 with CMake in this project

- **Named modules: not yet.** The CI image runs GCC 14, clang 18, and CMake 3.28 alongside
  clang-tidy 21.1.6 and cppcheck. Tooling maturity for C++20/23 modules across that entire
  stack is unmeasured. Any move to modules requires a measured spike inside the CI image
  (build, tidy, cppcheck, coverage, Valgrind), never preference. Until then, visibility is
  enforced via private headers in `src/<layer>/` plus `layers.py`.
- **Component = target.** One target per layer, `target_link_libraries(... PRIVATE ...)` by
  default, `PUBLIC` only when types appear in public headers. Rank becomes a CMake target
  property (`set_target_properties(dauercollect_domain PROPERTIES DAUERCOLLECT_RANK 0)`), and
  verification moves onto the target graph, including test targets.
- **Port: abstract base class with `virtual`**, matching today's three ports. `concept`-based
  templates only if M2 bench measurements prove virtual dispatch overhead matters on the per-CAN-frame path.
- **Test double: `dauercollect_<layer>_testing` target**, linked only by test executables.

## 5. Adoption roadmap

Nothing here jumps ahead of an increment; each step has its own bounded scope and PR.

| # | Step | Status / When |
|---|---|---|
| 1 | Component rank table (section 2.2) | **done** (this document) |
| 2 | Warnings as errors and `PRIVATE` by default | **done** (M0) |
| 3 | God-file splits into private `src/<layer>/` specialists + `layers.py` private-header isolation, DAG check, and `apps/`/`tests/`/`fuzz/` coverage | **done** (M1) |
| 4 | Five-field responsibility header enforced in `ci/checks/layers.py` | **done** (M1) |
| 5 | Generated Mermaid dependency graphs + inventory in `docs/ARCHITECTURE_MAP.md`, CI-checked via `ci/checks/architecture_graph.py --check` | **done** (M1) |
| 6 | Mutation self-tests for `layers.py` (cycle, upward edge, same-rank edge, OS header in core, private header leak) | CI tooling, ready anytime |
| 7 | Enable `readability-function-cognitive-complexity` with measured baseline and ratchet | CI tooling, ready anytime |
| 8 | One CMake target per layer, target rank check, `*_testing` rule | owner decision: before M3 or alongside `store` |
| 9 | Monotonic clock port | M4, first testable user (uplink backoff and window) |
| 10 | Mutation testing (Mull or equivalent) | measured spike; unscheduled |
| 11 | 3-to-5 span validation: track orchestrated files, co-change frequency, and surviving mutants per orchestrator | every increment from M3 onward |

## 6. Where the method and the project diverged

| Point | Method | Project | Resolution |
|---|---|---|---|
| Text-based checking | "never rely on text search" | `layers.py` parses `#include` via regex | Stays (to be backed by mutation self-tests) until target-per-layer CMake exists (step 8). Within a single CMake target, `#include` is the actual dependency edge. |
| Speculative ports | ports appear on the second user | P10 asks for clock, bus, disk, and network behind ports | Reconciled: the deterministic test double counts as the second user. A port is created when the first test needs it. |
| Clock port first | start with clock port | `timebase` is scheduled for M6 (ADR-0006) | Split: **monotonic** clock (deadlines, backoff) arrives in M4; **wall-clock** time model remains in M6. |
| Directories with < 3 files | do not create | "directory is born with its first real file" (07) | Top-level layers follow 07. Subdirectories acting as coordinators inside a layer appear only at 3+ files. |
| C++ modules | prefer if toolchain supports | unmeasured | Deferred until a measured spike inside the CI image (section 4). |
| Backend vs UI | backend owns facts | no UI | Owner is whoever persists the fact (P6) or publishes it (P8). |
| Vectis measurements | call cost, `lib.rs` criticality | different project, different language | No external numbers imported; everything is measured here. |

## 7. Pending owner decisions

| Decision | Options |
|---|---|
| When to split into one CMake target per layer | before M3 as a standalone PR; or alongside `store` in M3 |
| 3-to-5 files per orchestrator | accept as `[provisional]` to measure; or pick another band |
| `InMemoryReadingQueue` | move out of product into `dauercollect_queue_testing`; or keep in product and expose the diskless mode in `apps/` that its header promises |
