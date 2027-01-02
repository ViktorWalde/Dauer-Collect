#!/usr/bin/env python3
"""Generate and verify `docs/ARCHITECTURE_MAP.md` directly from C++ includes and metadata.

Produces:
1. A Mermaid Layer Rank Dependency Graph (Rank 0..4).
2. A Mermaid Module & File Dependency Graph grouping ports, specialists, orchestrators,
   and the composition root (highlighting private specialists vs public interfaces).
3. A complete File-by-File Responsibility Inventory (unit, layer, role, visibility, LOC,
   criticality, responsibility, orchestrated by).

Usage:
  python3 -I ci/checks/architecture_graph.py --write   # regenerate docs/ARCHITECTURE_MAP.md
  python3 -I ci/checks/architecture_graph.py --check   # fail CI if doc drifts from code
"""

from __future__ import annotations

import argparse
import collections
import dataclasses
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
TARGET_DOC = ROOT / "docs" / "ARCHITECTURE_MAP.md"

INCLUDE_RE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.MULTILINE)
FIELD_RE = re.compile(
    r"^///\s*(Responsibility|Role|Orchestrated by|Criticality|Documented in):\s*(.+)$",
    re.MULTILINE,
)

LAYER_RANKS: dict[str, int] = {
    "domain": 0,
    "platform": 0,
    "serialization": 1,
    "acquisition": 1,
    "queue": 2,
    "uplink": 2,
    "app": 3,
    "apps": 4,
}


@dataclasses.dataclass(frozen=True)
class UnitInfo:
    unit_id: str
    layer: str
    rank: int
    visibility: str  # public | private | entry
    role: str
    criticality: str
    responsibility: str
    orchestrated_by: str
    files: tuple[str, ...]
    loc: int
    depends_on: tuple[str, ...]


def node_id(unit_id: str) -> str:
    return re.sub(r"[^a-zA-Z0-9_]", "_", unit_id)


def parse_metadata(path: pathlib.Path) -> dict[str, str]:
    lines = path.read_text(encoding="utf-8").splitlines()[:25]
    fields: dict[str, str] = {}
    current_field: str | None = None

    for line in lines:
        match = FIELD_RE.match(line)
        if match:
            current_field = match.group(1)
            fields[current_field] = match.group(2).strip()
            continue

        if current_field is not None and line.startswith("///"):
            continuation = line[3:].strip()
            if continuation:
                fields[current_field] = f"{fields[current_field]} {continuation}"
                continue

        current_field = None

    return fields


def unit_key_for_file(path: pathlib.Path) -> tuple[str, str, str] | None:
    rel = path.relative_to(ROOT)
    parts = rel.parts
    stem = path.stem
    if parts[0] == "include" and len(parts) == 4:
        layer = parts[2]
        return f"{layer}/{stem}", layer, "public"
    if parts[0] == "src" and len(parts) == 3:
        layer = parts[1]
        public_header = ROOT / "include" / "dauercollect" / layer / f"{stem}.hpp"
        visibility = "public" if public_header.exists() else "private"
        return f"{layer}/{stem}", layer, visibility
    if parts[0] == "apps" and len(parts) == 2:
        return f"apps/{stem}", "apps", "entry"
    return None


def resolve_include_to_unit(source: pathlib.Path, header: str) -> str | None:
    if header.startswith("dauercollect/"):
        candidate = ROOT / "include" / header
    else:
        candidate = (source.parent / header).resolve()
    if not candidate.exists():
        return None
    try:
        candidate.relative_to(ROOT)
    except ValueError:
        return None
    info = unit_key_for_file(candidate)
    return info[0] if info is not None else None


def collect_units() -> list[UnitInfo]:
    grouped_files: dict[str, list[pathlib.Path]] = collections.defaultdict(list)
    meta_by_unit: dict[str, tuple[str, str]] = {}

    production_files = sorted(
        [
            *ROOT.glob("include/dauercollect/*/*.hpp"),
            *ROOT.glob("src/*/*.hpp"),
            *ROOT.glob("src/*/*.cpp"),
            *ROOT.glob("apps/*.cpp"),
        ]
    )

    for path in production_files:
        key_info = unit_key_for_file(path)
        if key_info is None:
            continue
        unit_id, layer, visibility = key_info
        grouped_files[unit_id].append(path)
        if unit_id not in meta_by_unit or visibility == "public":
            meta_by_unit[unit_id] = (layer, visibility)

    units: list[UnitInfo] = []
    for unit_id in sorted(grouped_files):
        files = sorted(grouped_files[unit_id])
        layer, visibility = meta_by_unit[unit_id]
        # Prefer header metadata when a .hpp/.cpp pair exists.
        primary = next((f for f in files if f.suffix == ".hpp"), files[0])
        fields = parse_metadata(primary)

        deps: set[str] = set()
        total_loc = 0
        for file_path in files:
            text = file_path.read_text(encoding="utf-8")
            total_loc += len(text.splitlines())
            for header in INCLUDE_RE.findall(text):
                dep_unit = resolve_include_to_unit(file_path, header)
                if dep_unit is not None and dep_unit != unit_id:
                    deps.add(dep_unit)

        units.append(
            UnitInfo(
                unit_id=unit_id,
                layer=layer,
                rank=LAYER_RANKS[layer],
                visibility=visibility,
                role=fields.get("Role", "unknown"),
                criticality=fields.get("Criticality", "unspecified"),
                responsibility=fields.get("Responsibility", ""),
                orchestrated_by=fields.get("Orchestrated by", ""),
                files=tuple(str(f.relative_to(ROOT)) for f in files),
                loc=total_loc,
                depends_on=tuple(sorted(deps)),
            )
        )

    units.sort(key=lambda u: (u.rank, u.layer, u.unit_id))
    return units


def render_document(units: list[UnitInfo]) -> str:
    by_id = {u.unit_id: u for u in units}

    # Layer-level edges
    layer_edges: set[tuple[str, str]] = set()
    for unit in units:
        for dep in unit.depends_on:
            dep_layer = by_id[dep].layer
            if dep_layer != unit.layer:
                layer_edges.add((unit.layer, dep_layer))

    lines: list[str] = [
        "# Architecture Dependency Map",
        "",
        "Auto-generated from the real C++ `#include` graph and 5-field responsibility headers by",
        "`ci/checks/architecture_graph.py`. Verified on every PR (`ci/jobs/static.sh`): any drift",
        "between code and diagrams fails the static gate.",
        "",
        "## 1. Layer Rank Graph (Acyclic DAG)",
        "",
        "Dependencies strictly descend in rank (`Rank 4 -> Rank 0`). Same-rank layers never depend",
        "on each other, and `domain`, `serialization`, and `app` include zero OS/system headers.",
        "",
        "```mermaid",
        "flowchart TD",
    ]

    for layer, rank in sorted(LAYER_RANKS.items(), key=lambda kv: (-kv[1], kv[0])):
        lines.append(f'    layer_{layer}["{layer} (Rank {rank})"]')
    for src_layer, dst_layer in sorted(layer_edges):
        lines.append(f"    layer_{src_layer} --> layer_{dst_layer}")
    lines.append("```")

    lines.extend(
        [
            "",
            "## 2. Intra-Component Specialist and Orchestrator Graphs",
            "",
            "Critical adapters are decomposed into single-responsibility **private specialists**",
            "(living in `src/<layer>/`, inaccessible across layers) coordinated by a thin",
            "**orchestrator** that implements the public port.",
            "",
        ]
    )

    for focus_layer, title in (
        ("acquisition", "Acquisition (`acquisition/`)"),
        ("queue", "Durable Queue (`queue/`)"),
        ("uplink", "MQTT Uplink (`uplink/`)"),
        ("app", "Application Core and Composition Root (`app/` + `apps/`)"),
    ):
        lines.append(f"### {title}")
        lines.append("")
        lines.append("```mermaid")
        lines.append("flowchart LR")

        target_layers = {focus_layer} if focus_layer != "app" else {"app", "apps"}
        sub_units = [u for u in units if u.layer in target_layers]
        sub_ids = {u.unit_id for u in sub_units}
        external_deps: set[str] = set()

        for unit in sub_units:
            for dep in unit.depends_on:
                if dep not in sub_ids:
                    external_deps.add(dep)

        for unit in sub_units:
            badge = f"{unit.role}, {unit.visibility}"
            lines.append(f'    {node_id(unit.unit_id)}["{unit.unit_id} ({badge})"]')
        for dep in sorted(external_deps):
            dep_unit = by_id[dep]
            lines.append(f'    {node_id(dep)}["{dep} ({dep_unit.role})"]')
        for unit in sub_units:
            for dep in unit.depends_on:
                lines.append(f"    {node_id(unit.unit_id)} --> {node_id(dep)}")

        lines.append("```")
        lines.append("")

    lines.extend(
        [
            "## 3. Complete Production Unit Inventory",
            "",
            "Every production `.hpp`/`.cpp` pair counts as one architectural unit",
            "([08-responsibilities.md](engineering/08-responsibilities.md)).",
            "",
            "| Rank | Unit | Role | Visibility | LOC | Criticality | Responsibility | Direct Dependencies |",
            "|---|---|---|---|---:|---|---|---|",
        ]
    )

    for unit in units:
        deps_text = ", ".join(f"`{d}`" for d in unit.depends_on) if unit.depends_on else "--"
        resp_text = unit.responsibility.replace("|", "\\|")
        lines.append(
            f"| {unit.rank} | `{unit.unit_id}` | {unit.role} | {unit.visibility} | {unit.loc} | "
            f"{unit.criticality} | {resp_text} | {deps_text} |"
        )

    lines.extend(
        [
            "",
            "## 4. File-to-Unit Mapping",
            "",
            "| Unit | Files | Orchestrated By |",
            "|---|---|---|",
        ]
    )

    for unit in units:
        files_text = ", ".join(f"`{f}`" for f in unit.files)
        orch_text = unit.orchestrated_by.replace("|", "\\|")
        lines.append(f"| `{unit.unit_id}` | {files_text} | {orch_text} |")

    lines.append("")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description="Generate or verify docs/ARCHITECTURE_MAP.md")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--write", action="store_true", help="Write docs/ARCHITECTURE_MAP.md")
    group.add_argument("--check", action="store_true", help="Verify docs/ARCHITECTURE_MAP.md is up to date")
    args = parser.parse_args()

    units = collect_units()
    expected = render_document(units)

    if args.write:
        TARGET_DOC.write_text(expected, encoding="utf-8")
        print(f"wrote {TARGET_DOC.relative_to(ROOT)} ({len(units)} units mapped)")
        return 0

    if not TARGET_DOC.exists():
        print(
            f"FAILED: {TARGET_DOC.relative_to(ROOT)} does not exist; run python3 -I ci/checks/architecture_graph.py --write",
            file=sys.stderr,
        )
        return 1

    actual = TARGET_DOC.read_text(encoding="utf-8")
    if actual != expected:
        print(
            f"FAILED: {TARGET_DOC.relative_to(ROOT)} is out of date with the C++ include graph or metadata; "
            "run python3 -I ci/checks/architecture_graph.py --write",
            file=sys.stderr,
        )
        return 1

    print(f"ok: {TARGET_DOC.relative_to(ROOT)} matches code ({len(units)} units)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
