# 05 -- Verification, Local CI, and GitHub Actions

How the project proves it meets [02](02-requirements.md) and handles every failure mode in
[03](03-failure-model.md). This is the **M0 safety net**: it exists before any C++ changes
land (RNF-64).

Status: **implemented in M0** (PR #1) and expanded in M1 (fuzz regression in CTest,
architecture-map verification, and continuous delivery CD pipeline). `main` branch protection
(rule 1) is configured on GitHub, outside the repository.

## 1. Discipline rules

1. **No C++ merges without a green PR.** Protected `main`: PR required, a single required
   aggregator check (`ci-ok`), up-to-date branch, linear history, no force pushes.
2. **One source of truth for jobs.** Each job is a script in `ci/jobs/`. GitHub Actions and
   `ci/run-local.sh` call **the exact same scripts inside the exact same container image**.
   Previously `ci.yml` and `ci-local.sh` duplicated job logic in two places (E-05) and used
   different CMake versions (E-04); that is eliminated.
3. **Toolchain pinned inside the image.** `ci/image/Dockerfile` pins the base image by digest,
   the apt toolchain by explicit version (GCC, clang and its runtime, CMake, Valgrind,
   cppcheck), the remaining packages via a dated snapshot (`snapshot.ubuntu.com`, amd64 only),
   and static tools plus actionlint by version and SHA-256 hash. Upgrading the toolchain is a
   PR that edits one of those pins.

   Declared asymmetry: arm64 pulls from `ports.ubuntu.com`, which apt does not map to
   snapshots and whose snapshot is not public. On arm64 the toolchain is identical (same
   explicit versions); transitive dependencies float within Ubuntu 24.04. If a pinned version
   disappears from the repository, the build fails instead of silently switching versions.

   Implemented in M0 differently from the initial sketch (publishing to GHCR and referencing
   by digest): each job **builds** the image from the Dockerfile with GitHub Actions caching.
   With everything pinned inside the Dockerfile the result is identical, without the
   chicken-and-egg problem of publishing an image before the CI that uses it exists. The
   `image.yml` workflow became unnecessary.

   Accepted risk: `snapshot.ubuntu.com` fails intermittently (500/503 and slowness observed on
   the first build). The Dockerfile retries with backoff and timeout, and **does not** fall
   back to the live archive -- failing is better than silently swapping the toolchain. Actions
   image caching limits exposure: the snapshot is hit only when `ci/image` changes or the
   cache expires (7 days unused; the nightly keeps it warm).
4. **A non-deterministic test is not a test.** `TZ=UTC`, `LC_ALL=C`, fixed and printed seeds,
   no wall clock, no order dependency. A flaky test is a bug-priority defect, never "just
   re-run it."
5. **The failure path is tested just like the happy path.** Every failure mode in 03 has a
   test injecting it (RNF-61); the table in 03 points to that test.
6. **A gate that cannot fail is not a gate.** Every check exits non-zero on failure:
   sanitizers with `-fno-sanitize-recover=all`, Valgrind with `--error-exitcode`, coverage
   with a floor, fuzzing with a regression corpus.

## 2. Failure-oriented verification pyramid

| Layer | What it proves | Tool | Where it runs |
|---|---|---|---|
| Static | style, defects detectable without running, layer boundaries, architecture map freshness | clang-format, clang-tidy, cppcheck, `layers.py`, `architecture_graph.py --check`, `compile_db.py`, actionlint, shellcheck | every PR |
| Unit | logic of each component over fake ports | test harness + CTest | every PR, all variants |
| Property / fuzz | parsers and formats against arbitrary input; round-trips; equivalence against reference | libFuzzer + versioned corpus | regression on every PR; nightly campaign |
| Contract | what the project understood from specs matches real implementations | Mosquitto (MQTT), cross-process DDS | every PR |
| Fault injection | every row of 03 | scripted fault-injecting ports + degraded real environment | every PR (fast); nightly (slow) |
| Enumerated crash | durability at **every** write point | I/O operation counter + `SIGKILL` at point i | every PR |
| Load / soak | performance and resource RNFs | bus load generator + cgroup limits | nightly; target bench |
| Dynamic memory | UB, leaks, stdlib misuse | ASan+UBSan, strict UBSan, Valgrind, libstdc++ debug | every PR |

### 2.1 Deterministic fault injection

| Failure | Deterministic mechanism | Realistic mechanism (complementary) |
|---|---|---|
| Disk: `ENOSPC`, `EIO`, slow `fsync` | filesystem port failing on operation N | small `size=` `tmpfs` in container |
| Power cut | **enumerated crash**: run workload once counting I/O ops (N); for each i in 1..N, child dies at op i; parent reopens and checks invariants | `SIGKILL` at varied instants (current test) |
| Network: refusal, dead route, latency, loss, reset | scripted fake transport port | Toxiproxy between collector and Mosquitto |
| Clock: unsynchronized, step | fake clock port | -- |
| Bus: silence, burst, bus-off | scripted fake source | `vcan` + `cangen`/DauerSim where runner allows module |
| Hung/dead component | `bus/inproc` adapter with an unresponsive peer | `SIGSTOP`/`SIGKILL` on real process |
| Memory | every bounded buffer tested at its cap | cgroup `MemoryMax` during soak |

Enumerated crash testing is the quality leap over V1.0: today `crash_safety_tests` kills at a
handful of chosen points; enumerated crash testing kills at **every** point, and any new write
point enters the test automatically.

## 3. Local CI

```text
ci/
  image/Dockerfile              # exact same image as CI, pinned
  image/static-tools.txt        # clang-format, clang-tidy, ninja by version + hash
  checks/
    layers.py                   # layer ranks, private headers, DAG, 5-field metadata
    architecture_graph.py       # generates/verifies docs/ARCHITECTURE_MAP.md
    compile_db.py               # compilation database consistency
  jobs/                         # one script per job, no CI-specific glue inside
    static.sh  workflow.sh  coverage.sh  mqtt.sh  flaky.sh  package.sh
  lib.sh                        # shared helpers: preset -> configure, build, ctest + JUnit
  jobserver.sh                  # CPU/RAM budget and GNU make jobserver
  tidy_cache.py                 # content-addressed clang-tidy verdict cache
  run-local.sh                  # single entry point (host and Actions)
tools/hooks/
  pre-commit                    # formats/checks only changed files (< 5 s)
  pre-push                      # ci/run-local.sh quick
tools/install-hooks.sh          # enables hooks (optional, per developer)
```

Usage:

```bash
ci/run-local.sh quick          # static + gcc debug -- before every push
ci/run-local.sh pr             # exact PR check suite
ci/run-local.sh nightly        # pr + flake hunter, cache disabled
ci/run-local.sh package        # Release build + tests + .deb/.tar.gz + smoke + SHA256SUMS
ci/run-local.sh asan valgrind  # individual jobs
```

Preserves what the legacy `ci-local.sh` already got right: source tree copied into the
container (host `build/` untouched), broker on an isolated docker network, job names validated
before building the image.

### 3.1 Parallelism and resource budget

Requested jobs run **concurrently**, sharing a single CPU and RAM budget
([`ci/jobserver.sh`](../../ci/jobserver.sh)):

| Resource | Rule | Rationale |
|---|---|---|
| CPU | `max(ceil(0.8 N), N - used_by_others)`, sampled every 2 s | owner rule: at least 80 % of logical CPUs, plus whatever else is idle |
| RAM | `(available + used_by_CI - reserve) / 512 MiB` slots; reserve = `max(2 GiB, 10 % of RAM)` | without swap, running out of memory triggers OOM; largest measured process (clang-tidy) reaches 350 MB |
| Effective | `min(CPU, RAM)`, never below 1 | memory beats CPU: a slower build beats an OOM kill |

"Used by others" is total host CPU usage minus CI containers, which all run inside
`dauerci.slice` specifically so it can be measured. The budget is enforced via a **jobserver**
(GNU make protocol over a FIFO mounted into every container): each token represents one heavy
process. Ninja 1.13 in the image consumes tokens natively; CTest acquires them through
`ci_ctest` in `ci/lib.sh`; the scheduler takes one when launching each job (its implicit ninja
slot). Passing `-j` would make ninja ignore the jobserver -- therefore no CI build passes
`-j`.

Failure as the default case applies here too:

| Failure | Handling |
|---|---|
| Runaway memory job | per-container `--memory` cap: the job dies alone, host survives |
| Host runs low on RAM anyway | `--oom-score-adj 500`: kernel kills CI before the editor; end of run reports OOM count (`memory.events` of slice) |
| Lost token (process `SIGKILL`ed holding a token) | when zero jobs remain running and FIFO is empty, pool is recreated cleanly |
| Interrupted run (Ctrl-C) | run's containers removed by name, along with broker and network |
| Two concurrent runs | `flock`: second waits; running both would double the budget |
| Host load shifts mid-run | budget expands and contracts on every sample, never below the 80 % floor |

Launch order: longest-running job from the previous run starts first
(`build/ci-state/durations-cache<0|1>`, split by cache on/off); the 2 s admission stagger
applies only behind jobs taking 20 s or longer. With full concurrency, wall time approaches
the longest single job.

Overrides: `CI_CPUS` (fixed slots), `CI_MEM_MB`, `CI_SLOT_MB`, `CI_SAMPLE_SECONDS`.

### 3.2 Local caches

| Cache | Key | Location |
|---|---|---|
| ccache (compilation) | preprocessed source + flags + compiler content | `build/ci-cache/ccache`, 5 GB cap |
| clang-tidy verdict | command, version, source file, every project header, `.clang-tidy`, `compile_commands.json` entry | `build/ci-cache/tidy`, evicted after 30 days unused |

Only passing clang-tidy verdicts enter the cache: a failing file is re-analyzed every run so
the cache can never turn a failure into a pass. Any cache error falls back to uncached
analysis.

Caches are **disabled** on GitHub Actions and in the `nightly` group (`CI_CACHE=0`): the
verdict that counts for merging comes from a clean build. On a developer machine caches stay
enabled (`CI_CACHE=1`) for fast iteration.

`act` (running Actions YAML locally) is **not** adopted: it reimplements the runner with
subtle discrepancies, and principle 2 already gives parity without it.

## 4. GitHub Actions

### 4.1 Workflows

| Workflow | Trigger | Contents | Target time |
|---|---|---|---|
| `ci.yml` | `pull_request`, `push` to `main`, `merge_group` | PR pipeline (4.2) | <= 15 min |
| `nightly.yml` | daily schedule + manual | full matrix, flake hunter (`flaky`), and packaging check (`package`) | <= 2 h |
| `security.yml` | PR + weekly | CodeQL (C++), dependency review where applicable | <= 20 min |
| `release.yml` | SemVer tag `vX.Y.Z[-pre]` + `workflow_dispatch` | continuous delivery (CD): validates tag/ancestry on `main`, runs full gates, packages `amd64` and `arm64`, runs smoke tests + `SHA256SUMS`, publishes GitHub Release (section 7) | <= 35 min |

### 4.2 PR pipeline (`ci.yml`)

```mermaid
flowchart LR
    I["image<br/>ci/image per arch<br/>(amd64, arm64), cached"] --> S & B
    S["static<br/>format, tidy, cppcheck,<br/>layers, arch-map, actionlint, shellcheck"] --> OK
    B["build-test<br/>gcc debug | clang debug | gcc release<br/>| aarch64 (arm64 runner)"] --> D & F & C & X
    D["dynamic<br/>asan+ubsan | strict ubsan<br/>| valgrind | hardened"]
    F["fuzz-regression<br/>corpus across every<br/>build-test variant"]
    C["contract<br/>Mosquitto | (M5) DDS"]
    X["fault + enumerated crash"]
    D & F & C & X --> V["coverage<br/>floor + ratchet"]
    V --> OK(["ci-ok<br/>single required check"])
```

`image` runs first with its own timeout (45 min). With the Actions cache warm it finishes in
seconds; when `ci/image` changes, building depends on `snapshot.ubuntu.com`, which took 16
minutes on the first run. Putting it inside `static` ate into `static`'s 20-minute timeout and
made upstream slowness look like a code failure.

`static` and `build-test` run in parallel after `image`. Serializing them (as in PR #6) meant
`static` (169 s, 128 s in clang-tidy) held up the entire matrix until 212 s into a 299 s PR.
Running the matrix on a PR where `static` fails costs runner time, not money: the repository
is public and standard Actions runners are free.

`ci-ok` depends on every job and fails if any job fails or is skipped. Requiring **one**
aggregator check instead of listing every job prevents a renamed job from silently dropping
out of branch protection.

`fuzz-regression` is not a separate job: every target in `fuzz/` becomes a CTest test (label
`fuzz`) executing the entire versioned corpus through the runner in `fuzz/support/` across
every variant of `build-test` -- gcc, clang, arm64, ASan+UBSan, libstdc++ debug, and Valgrind.
An earlier draft also planned a short fixed-seed fuzzing campaign in PRs. Measured on
2026-12-11 (clang 23 libFuzzer, ASan+UBSan, `-seed=1 -runs=5000`, three runs per target), a
fixed seed does not make campaigns reproducible: libFuzzer reloads the corpus on wall-clock
intervals and feeds comparison operands (including addresses perturbed by ASLR) into
mutations. Even with `-reload=0 -use_cmp=0`, `mqtt_codec` produced two different outcomes in
eight runs, and disabling ASLR (`setarch -R`) is blocked by Docker seccomp and remains
host-dependent. A gate that occasionally fails the same code violates determinism, so
exploration stays in `nightly.yml` (campaign not yet added), and every finding enters the
minimized corpus as a deterministic regression test. For local exploration, the `fuzz` preset
builds all targets with libFuzzer, ASan, and UBSan.

### 4.3 Workflow hardening

| Rule | Rationale |
|---|---|
| Actions pinned by **full SHA**, version in comment; Dependabot for `github-actions` | tags can be moved; SHAs cannot |
| Top-level `permissions: {}`, least privilege per job | write-scoped tokens are the primary abuse vector |
| `timeout-minutes` on every job | a wedged job must not tie up a runner for 6 h |
| `concurrency` with `cancel-in-progress` (already enabled) | feedback on the latest commit |
| Jobs inside the `ci/image` container (digest base, snapshot apt) | exact toolchain parity with `run-local.sh` |
| Wheels/packages pinned by version **and hash** | E-05 |
| `persist-credentials: false` on checkout | keeps tokens out of `.git/config` on the runner |
| No secrets in PR jobs; self-hosted runners **never** on fork PRs | public repository |
| Failure artifacts: logs, `LastTest.log`, fuzz crash inputs, coverage report | diagnose without reproducing |
| CTest JUnit output annotated on PR | failures readable without opening raw logs |
| SARIF analysis (clang-tidy, cppcheck, CodeQL) uploaded to code scanning | inline findings on PR diffs |

### 4.4 Target architecture

The target is aarch64 (Cortex-A53). PRs compile and run tests on a hosted arm64 runner
(`ubuntu-24.04-arm`) to catch architecture differences (alignment, unsigned `char`, byte order
in protocol code). Performance is **not** measured there: RNF-10..14 are measured on the real
Pi Zero 2 W bench (M2), optionally as a self-hosted runner restricted to `nightly` on `main`.

Between the two sits Renode ([ADR-0007](adr/0007-renode-system-emulation.md), proposed):
full-system emulation with 512 MB RAM, no-RTC boot, and deterministic virtual-time fault
injection in `nightly`. Contingent on a spike and an aarch64 rootfs (M2).

### 4.5 Items to verify from M0

- whether hosted runners load the `vcan` kernel module (otherwise real SocketCAN tests run on
  the nightly bench);
- current state of `main` branch protection (not verified during diagnostics);
- `nightly` minute cost under the account plan.

## 5. Gates and thresholds

| Gate | Initial threshold | Evolution |
|---|---|---|
| Compiler warnings / clang-tidy | zero | -- |
| cppcheck | zero, with justified suppressions in file | -- |
| Sanitizers / Valgrind / libstdc++ debug | zero | -- |
| Line and branch coverage (llvm-cov) | value measured in M0 | **ratchet**: never decreases |
| Fuzz corpus | 100 % of inputs pass | every minimized crash enters the corpus |
| Layer & responsibility gate (`layers.py`) | strict rank descent, private header isolation, acyclic DAG, 5-field metadata | -- |
| Architecture map (`architecture_graph.py --check`) | zero drift between code and `docs/ARCHITECTURE_MAP.md` | regenerated whenever includes/metadata change |
| Compilation database (`compile_db.py`) | each source appears once in `compile_commands.json` with one `-std=` | -- |
| PR duration | <= 15 min | any job exceeding this moves to nightly |

## 6. Traceability

Each test carries the requirement or failure identifier it verifies (`RF-11`, `F-22`) in its
name or CTest label. A script in the `static` job verifies that every RF, RNF, and F marked
"handled" has at least one test referencing its identifier. An untested requirement fails the
gate.

## 7. Continuous delivery (CD), packaging, and installation

Delivery follows the same CI principle 2: **a single packaging recipe**
(`cmake/Packaging.cmake` + `ci/jobs/package.sh`), executed inside the pinned `ci/image/`
container both locally (`ci/run-local.sh package`) and on GitHub Actions
(`.github/workflows/release.yml`).

### 7.1 Delivery pipeline (`release.yml`)

```mermaid
flowchart LR
    V["validate<br/>SemVer + main ancestor<br/>+ SOURCE_DATE_EPOCH"] --> I["image<br/>amd64 + arm64"]
    I --> G["verify<br/>static, gcc, clang, arm64,<br/>asan, hardened, valgrind,<br/>coverage, mqtt"]
    G --> P["package<br/>amd64 + arm64<br/>release + ctest + .deb + .tar.gz<br/>+ smoke + SHA256SUMS"]
    P --> R["publish<br/>unify & verify SHA256SUMS<br/>+ artifact + GitHub Release"]
```

Security and determinism rules for delivery:

1. **No tags off `main`.** The `validate` job requires SemVer format (`vX.Y.Z` or
   `vX.Y.Z-pre`) and proves via `git merge-base --is-ancestor` that the tagged commit went
   through PR review and sits on `main`'s history.
2. **No artifacts without green gates.** `package` starts only after `verify` passes every
   static, dynamic, coverage, and MQTT contract gate, and `ci/jobs/package.sh` itself runs the
   full CTest suite against the `Release` binary packaged into the artifact.
3. **Reproducible packaging and smoke testing.** The `.tar.gz` archive is built with
   `--sort=name`, owner `0:0`, `gzip -9n`, and `--mtime="@${SOURCE_DATE_EPOCH}"`. Before
   uploading anything, the job extracts the `.tar.gz`, runs `dauercollect_app --help`,
   executes a simulated cycle with a real journal (verifying on-disk persistence), runs
   `install.sh --dry-run`, and inspects the `.deb` (`dpkg-deb --info`, `--contents`, and
   `ExecStart=/usr/bin/dauercollect_app` inside the systemd unit).
4. **Least privilege and controlled publishing.** Only `publish` receives `contents: write`.
   Manual dispatches (`workflow_dispatch`) default to dry-run mode (`publish_release=false`),
   building and validating the consolidated bundle without publishing a release. Existing
   releases are never overwritten.

### 7.2 Artifacts produced per architecture (`amd64` and `arm64`)

| Artifact | Target | Main contents |
|---|---|---|
| `dauercollect_<version>_<arch>.deb` | Debian, Ubuntu, Raspberry Pi OS | `/usr/bin/dauercollect_app`, `/usr/lib/systemd/system/dauercollect.service` (`ExecStart=/usr/bin/dauercollect_app`), `postinst`/`prerm` scripts, docs |
| `dauercollect-<version>-linux-<arch>.tar.gz` | Any Linux (without `dpkg`) | `bin/dauercollect_app`, `lib/systemd/system/dauercollect.service` (`ExecStart=/usr/local/bin/dauercollect_app`), `share/dauercollect/install.sh`, `uninstall.sh`, `BUILD-INFO.txt` |
| `BUILD-INFO-<arch>.txt` | Traceability | version, architecture, commit, `SOURCE_DATE_EPOCH`, compiler and CMake versions |
| `SHA256SUMS` | Integrity verification | unified SHA-256 checksums for every file in the release |

### 7.3 Target installation, upgrade, and rollback

- **Via `.deb` (recommended on Raspberry Pi OS / Debian / Ubuntu):**
  `sha256sum -c SHA256SUMS` followed by `sudo apt install ./dauercollect_<ver>_arm64.deb`.
  `postinst` reloads systemd and restarts the service only if it was already active; `prerm`
  stops and disables on removal while preserving `/var/lib/dauercollect`.
- **Via `.tar.gz`:** extract and run `sudo share/dauercollect/install.sh`. The script verifies
  the binary (`--help`) before touching the system, saves a `.prev` backup of the prior
  binary, performs an atomic swap (`install` to `.new` + `mv -f`), preserves any customized
  `dauercollect.service` (writing the new template to `.new` unless `--force-unit` is passed),
  and reloads systemd. Immediate rollback:
  `sudo mv -f /usr/local/bin/dauercollect_app.prev /usr/local/bin/dauercollect_app && sudo systemctl restart dauercollect.service`.
