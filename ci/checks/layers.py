#!/usr/bin/env python3
"""Enforce layer boundaries, private-header isolation, acyclic file graphs, and responsibility metadata.

Rules verified on every PR (docs/engineering/07-directory-structure.md and 08-responsibilities.md):
1. Layer dependency ranks strictly descend (`domain` / `platform` -> `serialization` /
   `acquisition` -> `queue` / `uplink` -> `app` -> `apps`); core layers (`domain`, `app`,
   `serialization`) may not include OS/system headers.
2. Private headers in `src/<layer>/*.hpp` may only be included from the same `src/<layer>/`
   directory (no cross-layer leaks of internal specialists).
3. The file-level `#include` graph across `include/`, `src/`, and `apps/` must be a DAG
   (zero circular includes).
4. Every production `.hpp` and `.cpp` file (`include/`, `src/`, `apps/`) must declare the
   5-field responsibility header (`Responsibility`, `Role`, `Orchestrated by`, `Criticality`,
   `Documented in`).

Usage: python3 -I ci/checks/layers.py   (from repository root)
"""

from __future__ import annotations

import collections
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', re.MULTILINE)
STANDARD_HEADER_RE = re.compile(r"^[a-z_]+$")

REQUIRED_FIELDS = (
    "Responsibility",
    "Role",
    "Orchestrated by",
    "Criticality",
    "Documented in",
)
VALID_ROLES = {"port", "specialist", "coordinator", "orchestrator", "composition root"}

PORTS = (
    "dauercollect/acquisition/reading_source.hpp",
    "dauercollect/queue/reading_queue.hpp",
    "dauercollect/uplink/reading_publisher.hpp",
)

# layer -> (allowed project include prefixes, system headers permitted?)
RULES: dict[str, tuple[tuple[str, ...], bool]] = {
    "domain": (("dauercollect/domain/",), False),
    "app": (
        ("dauercollect/domain/", "dauercollect/app/", "dauercollect/platform/number_scanning.hpp")
        + PORTS,
        False,
    ),
    "serialization": (
        (
            "dauercollect/domain/",
            "dauercollect/serialization/",
            "dauercollect/platform/number_scanning.hpp",
        ),
        False,
    ),
    "platform": (("dauercollect/platform/",), True),
    "acquisition": (
        ("dauercollect/domain/", "dauercollect/acquisition/", "dauercollect/platform/"),
        True,
    ),
    "queue": (
        (
            "dauercollect/domain/",
            "dauercollect/queue/",
            "dauercollect/serialization/",
            "dauercollect/platform/",
        ),
        True,
    ),
    "uplink": (
        (
            "dauercollect/domain/",
            "dauercollect/uplink/",
            "dauercollect/serialization/",
            "dauercollect/platform/",
        ),
        True,
    ),
    "apps": (("dauercollect/",), True),
}


def layer_of(path: pathlib.Path) -> str | None:
    parts = path.relative_to(ROOT).parts
    if parts[0] == "include" and len(parts) > 2:
        return parts[2]
    if parts[0] == "src" and len(parts) > 1:
        return parts[1]
    if parts[0] == "apps":
        return "apps"
    return None


def resolve_local_include(source: pathlib.Path, header: str) -> pathlib.Path | None:
    if header.startswith("dauercollect/"):
        candidate = ROOT / "include" / header
        return candidate if candidate.exists() else None
    candidate = (source.parent / header).resolve()
    try:
        candidate.relative_to(ROOT)
    except ValueError:
        return None
    return candidate if candidate.exists() else None


def check_metadata(path: pathlib.Path, text: str) -> list[str]:
    errors: list[str] = []
    rel = path.relative_to(ROOT)
    top_lines = "\n".join(text.splitlines()[:25])
    found: dict[str, str] = {}

    for field in REQUIRED_FIELDS:
        match = re.search(rf"^///\s*{re.escape(field)}:\s*(.+)$", top_lines, re.MULTILINE)
        if not match or not match.group(1).strip():
            errors.append(f"{rel}: missing required header field '/// {field}: ...'")
        else:
            found[field] = match.group(1).strip()

    role = found.get("Role")
    if role is not None and role.lower() not in VALID_ROLES:
        allowed = ", ".join(sorted(VALID_ROLES))
        errors.append(f"{rel}: invalid Role '{role}' (expected one of: {allowed})")

    return errors


def find_cycles(graph: dict[pathlib.Path, list[pathlib.Path]]) -> list[list[pathlib.Path]]:
    state: dict[pathlib.Path, int] = {}  # 0=unvisited, 1=visiting, 2=done
    stack: list[pathlib.Path] = []
    cycles: list[list[pathlib.Path]] = []

    def dfs(node: pathlib.Path) -> None:
        state[node] = 1
        stack.append(node)
        for neighbor in graph.get(node, ()):
            neighbor_state = state.get(neighbor, 0)
            if neighbor_state == 1:
                idx = stack.index(neighbor)
                cycles.append([*stack[idx:], neighbor])
            elif neighbor_state == 0:
                dfs(neighbor)
        stack.pop()
        state[node] = 2

    for node in sorted(graph):
        if state.get(node, 0) == 0:
            dfs(node)

    return cycles


def main() -> int:
    violations: list[str] = []
    graph: dict[pathlib.Path, list[pathlib.Path]] = collections.defaultdict(list)
    checked = 0

    production_files = sorted(
        [
            *ROOT.glob("include/**/*.hpp"),
            *ROOT.glob("src/**/*.hpp"),
            *ROOT.glob("src/**/*.cpp"),
            *ROOT.glob("apps/**/*.cpp"),
        ]
    )

    for path in production_files:
        layer = layer_of(path)
        if layer is None:
            continue
        if layer not in RULES:
            violations.append(
                f"{path.relative_to(ROOT)}: layer '{layer}' has no rule in {__file__}"
            )
            continue

        allowed, system_ok = RULES[layer]
        checked += 1
        text = path.read_text(encoding="utf-8")
        violations.extend(check_metadata(path, text))

        rel = path.relative_to(ROOT)
        is_src_layer_file = rel.parts[0] == "src"

        for kind, header in INCLUDE_RE.findall(text):
            if kind == '"':
                resolved = resolve_local_include(path, header)
                if resolved is not None:
                    graph[path].append(resolved)

                if header.startswith("dauercollect/"):
                    if not header.startswith(allowed):
                        violations.append(f'{rel}: {layer} cannot include "{header}"')
                else:
                    # Relative includes are only allowed for private headers inside the same
                    # `src/<layer>/` directory (no cross-layer private header leaks).
                    if not is_src_layer_file or resolved is None:
                        violations.append(
                            f'{rel}: relative include "{header}" is only permitted for same-layer private headers in src/{layer}/'
                        )
                    else:
                        resolved_rel = resolved.relative_to(ROOT)
                        if resolved_rel.parts[:2] != ("src", layer):
                            violations.append(
                                f'{rel}: private include "{header}" escapes layer src/{layer}/ ({resolved_rel})'
                            )
            elif not STANDARD_HEADER_RE.match(header) and not system_ok:
                violations.append(f"{rel}: {layer} cannot include <{header}>")

    # Tests and fuzz targets may not include private `src/` headers directly (except white-box
    # layer tests if explicitly allowed; currently all tests exercise public headers only).
    for path in sorted(
        [
            *ROOT.glob("tests/**/*.cpp"),
            *ROOT.glob("tests/**/*.hpp"),
            *ROOT.glob("fuzz/**/*.cpp"),
            *ROOT.glob("fuzz/**/*.hpp"),
        ]
    ):
        rel = path.relative_to(ROOT)
        text = path.read_text(encoding="utf-8")
        for kind, header in INCLUDE_RE.findall(text):
            if kind == '"' and ("../src/" in header or header.startswith("src/")):
                violations.append(
                    f'{rel}: test/fuzz file cannot bypass public API via private header "{header}"'
                )

    for cycle in find_cycles(graph):
        formatted = " -> ".join(str(node.relative_to(ROOT)) for node in cycle)
        violations.append(f"circular include detected: {formatted}")

    for violation in violations:
        print(violation)

    if violations:
        print(f"FAILED: {len(violations)} architecture/layer violation(s)")
        return 1

    print(
        f"ok: {checked} production files satisfy layer rules, private-header isolation, DAG acyclicity, and responsibility metadata"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
