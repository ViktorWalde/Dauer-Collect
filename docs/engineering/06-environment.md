# 06 -- Development Environment

Environment configuration for developing DauerCollect with the same rigor as CI. Resolves
findings E-01 through E-04 and E-07 through E-09 from [diagnostics](01-diagnostics.md).

By owner decision, `.vscode/`, `.claude/`, `CLAUDE.md`, and `AGENTS.md` remain **out of git**
(already listed in `.gitignore`). This document is the versioned reference for what those
local files should contain; the files themselves live only on the workstation.

## 1. Two environments, one contract

| Environment | Purpose | Toolchain |
|---|---|---|
| **Host** (CachyOS) | fast cycle: edit, compile, debug | GCC 16, clang 23, CMake 4.5 -- newer than CI |
| **CI image** (`ci/image/`) | verify before push; reproduce CI failures | exact CI toolchain: base by digest, apt by snapshot, tools by hash |

Having a newer host toolchain is an advantage: newer compilers flag issues older ones miss.
The rule is that **the image renders the verdict** (`ci/run-local.sh pr`), while the host is
for fast iteration.

## 2. Repository fixes (versioned, M0)

| Finding | Fix |
|---|---|
| E-01 `.clangd` with machine path | remove `--gcc-install-dir` from `.clangd`; clangd queries the real compiler in `compile_commands.json` for its includes via `--query-driver` (section 3) |
| E-03 line endings | create `.gitattributes`: `* text=auto eol=lf`; `fuzz/corpus/** binary`; test fixtures `binary` |
| E-04 CMake mismatch | CMake pinned inside the CI image and aligned with `cmakeMinimumRequired` in presets |

## 3. VS Code (local, untracked)

### 3.1 Extensions

Already installed and useful here: `vscode-clangd`, `cmake-tools`, `lldb-dap` / `vscode-lldb`,
`vscode-github-actions`, `shellcheck`, `hadolint`, `coverage-gutters`, `errorlens`,
`editorconfig`, `markdownlint`, `sarif-viewer`, `hexeditor` (for journals/segments and
corpus files).

Recommendation: create a VS Code **Profile** "DauerCollect C++" containing only these. Other
installed extensions (Go, Rust, ROS, Qt, Angular, ESLint, Prettier, Pylance...) add unused
indexers, noise, and RAM overhead.

Conflict to resolve (E-02): keep `cpptools` only if using the `cppdbg` debugger, and
**disable its IntelliSense engine**. Keep a single analysis engine: clangd, which mirrors the
`.clang-tidy` gate.

### 3.2 `.vscode/settings.json` (reference configuration)

VS Code **user** settings apply to every workspace. Any that conflict with the project must be
overridden here one by one (E-09): format on save for C++ only, tests via CTest rather than
TestMate, SonarLint excluded from C++, markdownlint and hadolint tuned to project style.

```jsonc
{
  // Single C++ analysis engine: clangd, mirroring the .clang-tidy gate.
  "C_Cpp.intelliSenseEngine": "disabled",
  // clangd pinned to CI clang-tidy version: run tools/setup-editor.sh once (E-08).
  "clangd.path": "${workspaceFolder}/build/editor-tools/bin/clangd",
  "clangd.arguments": [
    "--compile-commands-dir=${workspaceFolder}/build/debug",
    // Fixes E-01 portably: clangd queries real g++/clang++ for stdlib headers.
    "--query-driver=/usr/bin/g++*,/usr/bin/c++,/usr/bin/clang++*",
    "--background-index",
    "--clang-tidy",
    "--header-insertion=never",
    "--completion-style=detailed",
    "--pch-storage=memory"
  ],
  "clangd.detectExtensionConflicts": true,

  // CMake Tools strictly via presets: CMakePresets.json remains the source of truth.
  "cmake.useCMakePresets": "always",
  "cmake.configureOnOpen": true,
  "cmake.copyCompileCommands": "",

  // Tests via CTest (labels, presets). TestMate executes every build*/ binary with
  // --help for discovery; our harness ignores args and would run entire suites.
  "cmake.ctest.testExplorerIntegrationEnabled": true,
  "testMate.cpp.test.executables": "",
  // No extra ctest args: test presets already specify outputOnFailure.
  "cmake.ctestArgs": [],

  // Format on save for C++ only, via pinned clangd's clang-format. Markdown, JSON, YAML,
  // Python, and Dockerfile formatters would rewrite hand-crafted files.
  "editor.formatOnSave": false,
  "[cpp]": {
    "editor.defaultFormatter": "llvm-vs-code-extensions.vscode-clangd",
    "editor.formatOnSave": true
  },
  "editor.rulers": [100],
  "files.eol": "\n",
  "files.insertFinalNewline": true,
  "files.trimTrailingWhitespace": true,
  "[markdown]": { "files.trimTrailingWhitespace": false },

  // Exclude build and artifacts from search and file watchers.
  "files.watcherExclude": { "**/build/**": true },
  "search.exclude": { "**/build/**": true, "fuzz/corpus/**": true },

  // Editor linters aligned with project rules.
  "shellcheck.customArgs": ["--external-sources"],
  "sonarlint.analysisExcludesStandalone": "**/*.{c,cc,cpp,cxx,h,hh,hpp,hxx}",
  "markdownlint.config": {
    "MD013": { "line_length": 100, "tables": false, "code_blocks": false },
    "MD060": false
  },
  // DL3008: pinned via apt snapshot. DL4006: pipe ends in `sha256sum -c`.
  "hadolint.cliOptions": ["--no-color", "--ignore", "DL3008", "--ignore", "DL4006"],

  // Coverage from `ci/run-local.sh coverage`. lcov.info has container paths
  // (/tmp/work, see ci/lib.sh); second item is the absolute clone root
  // (the extension does not expand ${workspaceFolder} here).
  "coverage-gutters.coverageBaseDir": "build/ci-out/coverage",
  "coverage-gutters.coverageFileNames": ["lcov.info"],
  "coverage-gutters.remotePathResolve": ["/tmp/work/", "<clone root>/"]
}
```

Once per clone, in addition to `tools/setup-editor.sh`: run **CMake: Select Configure
Preset** -> `debug` (in the CMake panel, Project Status -> Configure; the status bar no longer
displays the preset). Without a selected preset, CMake Tools neither configures nor discovers
CTest suites. The choice is stored in VS Code global state per folder path, outside the repo.

### 3.3 `.vscode/tasks.json` (summary)

Thin wrappers over existing commands -- zero new logic inside the editor:

| Task | Command |
|---|---|
| Build + tests (default, `Ctrl+Shift+B`) | `cmake --workflow --preset debug` |
| Build only (debugger `preLaunchTask`) | `cmake --preset debug && cmake --build --preset debug` |
| Sanitizers | `cmake --workflow --preset debug-asan` |
| Static gates | `cmake --build --preset debug-gates` |
| Quick local CI | `ci/run-local.sh quick` |
| Full PR local CI | `ci/run-local.sh pr` |
| vcan bench | `scripts/vcan-demo.sh run` |

With `problemMatcher` `$gcc` so compiler and clang-tidy errors highlight inline in the editor.

### 3.4 `.vscode/launch.json` (summary)

Debugger `lldb-dap` (or CodeLLDB), always against the `debug` build. Every configuration sets
`"preLaunchTask": "build (debug)"`: without it, the debugger launches whatever stale binary
happens to sit on disk.

| Configuration | Target | Notes |
|---|---|---|
| Simulated collector | `dauercollect_app --max-cycles 50 --no-sync --debug` | journal in temp directory |
| SocketCAN collector | `dauercollect_app --source socketcan --can-interface vcan0` | requires `vcan-demo.sh setup` |
| Test suite | `dauercollect_${input}_tests` | `input` picks the suite |
| Crash test | `dauercollect_crash_safety_tests` | process calls `fork`: configure debugger to follow child when inspecting child crash |
| Fuzz target (M1) | `dauercollect_<target>_fuzz <file>` | reproduces a corpus entry |

In the multi-process phase (M5), a `compound` configuration launches `dc-acquire`, `dc-store`,
and `dc-uplink` together.

## 4. Host tools

| Tool | Status | Action |
|---|---|---|
| GCC 16, clang 23, CMake 4.5, Ninja | ok | -- |
| clang-tidy / clang-format | 23 on host, 21 pinned in CI | image renders the verdict; local is for iteration |
| valgrind, cppcheck, IWYU, llvm-cov, gcovr, AFL++, libFuzzer | installed | used by `ci/jobs/` |
| docker | ok | CI image, Mosquitto, Toxiproxy |
| can-utils, mosquitto-clients | verify `cangen`/`candump` | bench |
| **DDS** (E-07) | missing | **do not install from distro packages**: version must match the CI image and target. Build from pinned source via script in `tools/deps/` (M5), with matching `idlc`. The current `idlc` in `~/.local/bin` has unknown provenance and must not be used |
| aarch64 toolchain | missing | `aarch64-linux-gnu-gcc` + `qemu-user` to reproduce the arm64 job locally |

## 5. AI tooling (local, untracked)

Same policy as VS Code: local files whose design is documented here. Created **after** M0 so
they point to the actual CI and engineering docs.

| File | Contents |
|---|---|
| `CLAUDE.md` | project rules: invariants, principles P1..P10, no C++ without green CI, conventions, paths to requirements and ADRs |
| `.claude/agents/` | failure reviewer (checks changes against 03), durability auditor (log, cursor, enumerated crash), protocol auditor (MQTT, J1939, DDS QoS), test engineer (fault injection, fuzzing, traceability) |
| `.claude/skills/` | `verify` (runs `ci/run-local.sh`), `adr` (new ADR in standard format), `failure` (adds a failure mode with test), `fuzz` (new target + corpus) |
