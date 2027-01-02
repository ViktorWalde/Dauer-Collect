#!/usr/bin/env python3
"""Consistent compile database (compile_commands.json): each source once, single C++ standard.

Duplicate source: clang-tidy analyzes a file once per entry in the database. A source shared
by multiple targets (such as fuzz/support/standalone_main.cpp, previously listed in every
fuzz target) is compiled and analyzed N times: it was the slowest file in the static job at
7 x ~11 s. Shared sources belong in an OBJECT or STATIC library so they appear once.

Single standard: C++23 comes from `target_compile_features(dauercollect PUBLIC cxx_std_23)`.
Any target that does not inherit it falls back to the compiler default, which varies across
versions (C++20 on host GCC 16, C++17 on CI GCC 14), causing host/CI mismatches.

Usage: python3 -I ci/checks/compile_db.py build/debug/compile_commands.json
"""

import collections
import json
import pathlib
import shlex
import sys


def standard_of(entry: dict) -> str:
    arguments = entry.get("arguments") or shlex.split(entry["command"])
    flags = sorted({argument for argument in arguments if argument.startswith("-std=")})
    return " ".join(flags) or "(no -std=)"


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__.strip().splitlines()[-1], file=sys.stderr)
        return 2
    database = pathlib.Path(sys.argv[1])
    entries = json.loads(database.read_text(encoding="utf-8"))
    if not entries:
        print(f"failed: {database} is empty", file=sys.stderr)
        return 1
    failures = 0

    counts = collections.Counter(
        str(pathlib.Path(entry["directory"], entry["file"]).resolve()) for entry in entries
    )
    for path, count in sorted(counts.items()):
        if count > 1:
            print(f"{path}: {count} entries (compiled and analyzed {count} times)")
            failures += 1

    by_standard = collections.defaultdict(list)
    for entry in entries:
        by_standard[standard_of(entry)].append(entry["file"])
    if len(by_standard) > 1:
        # Tie-break by name so output does not depend on entry order in the database.
        groups = sorted(by_standard.items(), key=lambda item: (len(item[1]), item[0]))
        for standard, files in groups:
            sample = ", ".join(sorted(files)[:3])
            print(f"{standard}: {len(files)} entry(ies), e.g. {sample}")
        failures += 1

    if failures:
        print(f"failed: {failures} issue(s) in {database}", file=sys.stderr)
        return 1
    (standard,) = by_standard
    print(f"ok: {len(counts)} sources, each once, all with {standard}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
