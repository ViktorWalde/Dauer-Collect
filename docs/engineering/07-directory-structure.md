# 07 -- Directory Structure

Target layout for the entire repository. Rule inherited from DauerSim and preserved here: **a
directory is created with its first real file**, never empty. The tree below shows both what
exists today (M0/M1) and the planned increments ([04](04-architecture.md), section 10).

## 1. Repository tree

```text
Dauer-Collect/
|-- .github/
|   |-- workflows/            ci.yml, nightly.yml, security.yml, release.yml      (M0/M1)
|   |-- actions/ci-image/     single image-build recipe shared across jobs        (M0)
|   `-- dependabot.yml        SHA-pinned GitHub Actions updates                   (M0)
|-- ci/                                                                           (M0/M1)
|   |-- image/Dockerfile      CI toolchain: base by digest, apt by snapshot
|   |-- image/static-tools.txt clang-format, clang-tidy, ninja by version + hash
|   |-- jobs/                 one script per job (static, workflow, coverage,
|   |                         mqtt, flaky, package); shared by Actions & local
|   |-- checks/layers.py      layer ranks, private headers, DAG, 5-field metadata
|   |-- checks/architecture_graph.py generates & checks docs/ARCHITECTURE_MAP.md
|   |-- checks/compile_db.py  compilation database: unique sources, single -std
|   |-- coverage-floor.txt    coverage ratchet floor
|   |-- lib.sh                shared job helpers (preset, budgeted ctest, ccache)
|   |-- jobserver.sh          CPU/RAM budget and jobserver for concurrent jobs
|   |-- tidy_cache.py         content-addressed clang-tidy verdict cache
|   `-- run-local.sh          single local entry point; parallel job execution
|-- cmake/                    modular CMake configuration                         (M0/M1)
|   |-- Warnings.cmake  Sanitizers.cmake  Hardening.cmake  GccInstallDir.cmake
|   |-- Coverage.cmake  StaticAnalysis.cmake  Packaging.cmake
|   `-- cppcheck-suppressions.txt  ubsan-ignorelist.txt
|-- docs/
|   |-- OVERVIEW.md  ARCHITECTURE.md  MAP.md  HARDWARE_RESEARCH.md                (V1.0)
|   |-- ARCHITECTURE_MAP.md   auto-generated Mermaid graphs + unit inventory      (M1)
|   `-- engineering/          diagnostics, requirements, failure model, arch,
|       |                     verification/CI, environment, layout, responsibilities
|       `-- adr/              architecture decision records (ADR-0001..0007)
|-- idl/dauer/                versioned DDS event contracts                       (M5)
|-- include/dauercollect/     public API headers, one directory per layer
|   |-- domain/               (exists)
|   |-- acquisition/          (exists)
|   |-- serialization/        (exists)
|   |-- uplink/               (exists)
|   |-- platform/             (exists)
|   |-- app/                  (exists)
|   |-- queue/                (exists; replaced by store/ in M3)
|   |-- store/                segmented log, durable cursor, retention cap        (M3)
|   |-- bus/                  bus port + events                                   (M4)
|   |-- health/               modes, state machine, metrics                       (M4)
|   `-- timebase/             monotonic/wall clock, clock quality                 (M6)
|-- src/                      mirrors include/; private specialist headers live
|   |                         inside src/<layer>/ (never exported publicly)
|   |-- acquisition/          socketcan_io.hpp/.cpp (private), j1939.cpp, ...     (M1)
|   |-- queue/                journal_format.hpp/.cpp, journal_file.hpp/.cpp      (M1)
|   |                         (private specialists) + journal_reading_queue.cpp
|   |-- uplink/               reconnect_backoff.hpp/.cpp, tcp_transport.hpp/.cpp  (M1)
|   |                         (private specialists) + mqtt_codec.cpp,
|   |                         mqtt_reading_publisher.cpp
|   |-- bus/dds/  bus/inproc/                                                     (M4/M5)
|   `-- ...
|-- apps/
|   |-- dauercollect.cpp      single-process binary (bench, system tests)         (exists)
|   |-- dc-acquire/  dc-store/  dc-uplink/                                        (M5)
|-- tests/
|   |-- support/              harness, fixtures, fake ports                       (exists)
|   |-- unit/                 one suite per layer (migrating current suites)      (M1+)
|   |-- fault/                deterministic fault injection                       (M2)
|   |-- crash/                enumerated crash (replaces crash_safety)            (M3)
|   |-- contract/             MQTT against Mosquitto, cross-process DDS           (M1/M5)
|   `-- soak/                 load and long-duration soak (nightly/bench only)    (M2)
|-- fuzz/                     targets, support/, versioned seed corpus/           (M1)
|-- bench/                    RNF-90 measurements and microbenchmarks             (M2)
|-- tools/
|   |-- hooks/  install-hooks.sh  setup-editor.sh                                 (M0)
|   |-- deps/                 pinned DDS source build                             (M5)
|   `-- trace/                requirement -> test traceability                    (M2)
|-- scripts/                  bench: vcan-demo.sh, mqtt-e2e-check.sh              (exists)
|-- packaging/                                                                    (M1/M5)
|   |-- dauercollect.service  V1.0 single-process systemd unit                    (exists)
|   |-- install.sh  uninstall.sh  atomic .tar.gz installer and uninstaller        (M1)
|   |-- debian/               postinst, prerm scripts for .deb packages           (M1)
|   `-- systemd/              dc-*.service + dauer.target, Type=notify, watchdog  (M5)
|-- DauerSim/                 sibling product, untouched                          (exists)
|-- .gitattributes                                                                (M0)
|-- .clang-format  .clang-tidy  .clangd  .editorconfig  .gitignore                (exists)
|-- CMakeLists.txt  CMakePresets.json  README.md
```

Local, untracked (by owner decision): `.vscode/`, `.claude/`, `CLAUDE.md`, `AGENTS.md`,
`docsprivate/`, `build/`.

## 2. Dependency rules between directories

Enforced in CI (`ci/checks/layers.py`, [05](05-verification-and-ci.md) and
[08](08-responsibilities.md)):

```text
domain       <- stdlib only
timebase     <- domain
store, bus   <- domain, timebase                  (ports and logic; no direct syscalls)
health       <- domain
app          <- domain, store, bus, health, timebase (ports only)
acquisition, uplink, serialization <- domain, timebase (serialization: no OS headers)
src/<layer>/*.hpp (private specialists) <- same src/<layer>/ only (never cross-layer)
src/**/adapters (dds, socketcan, mqtt, file) <- lower layers + OS headers
apps/        <- everything: sole place that knows concrete adapters
```

## 3. Directory migrations

| From | To | When | Care required |
|---|---|---|---|
| `scripts/ci-local.sh` | `ci/run-local.sh` + `ci/jobs/` | M0 (done) | kept shortcut until README migrated |
| blocks inside `CMakeLists.txt` | `cmake/*.cmake` | M0 (done) | pure move; verified via `compile_commands.json` diff |
| monolithic adapter `.cpp` files | private specialists in `src/<layer>/` + thin orchestrator | M1 (done) | enforced by `layers.py` and `architecture_graph.py` |
| `docs/engenharia/` | `docs/engineering/` | M1 (done) | all cross-links and generated references updated |
| `tests/*_tests.cpp` | `tests/unit/` | M2 | preserve CTest labels |
| `tests/crash_safety_tests.cpp` | `tests/crash/` | M3 | evolves into enumerated crash testing |
| `queue/journal_*` | `store/` | M3 | keep v1 journal reader to migrate existing field data |
| `packaging/dauercollect.service` | `packaging/systemd/` | M5 | single-process unit stays available for bench |
