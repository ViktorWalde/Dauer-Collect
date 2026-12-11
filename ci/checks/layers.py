#!/usr/bin/env python3
"""Regra de dependencia entre camadas (docs/engenharia/07-estrutura-de-pastas.md, secao 2).

O nucleo (domain, app) nao pode conhecer Linux, disco, rede nem adaptador concreto, e
nenhuma camada chama para tras. Hoje isso so vale porque cada autor lembra; aqui vira
portao. Cada regra diz o que a camada PODE incluir do projeto; o resto reprova.

Uso: python3 -I ci/checks/layers.py   (da raiz do repositorio)
"""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]', re.MULTILINE)

# Cabecalho padrao do C++: <nome>, sem extensao nem subdiretorio. Tudo que nao casa (como
# <unistd.h>, <sys/socket.h>, <linux/can.h>) e cabecalho de sistema operacional.
STANDARD_HEADER = re.compile(r"^[a-z_]+$")

PORTS = (
    "dauercollect/acquisition/reading_source.hpp",
    "dauercollect/queue/reading_queue.hpp",
    "dauercollect/uplink/reading_publisher.hpp",
)

# camada -> (prefixos do projeto permitidos, aceita cabecalho de sistema operacional?)
RULES = {
    "domain": (("dauercollect/domain/",), False),
    "app": (("dauercollect/domain/", "dauercollect/app/",
             "dauercollect/platform/number_scanning.hpp") + PORTS, False),
    "serialization": (("dauercollect/domain/", "dauercollect/serialization/",
                       "dauercollect/platform/number_scanning.hpp"), False),
    "platform": (("dauercollect/platform/",), True),
    "acquisition": (("dauercollect/domain/", "dauercollect/acquisition/",
                     "dauercollect/platform/"), True),
    "queue": (("dauercollect/domain/", "dauercollect/queue/", "dauercollect/serialization/",
               "dauercollect/platform/"), True),
    "uplink": (("dauercollect/domain/", "dauercollect/uplink/", "dauercollect/serialization/",
                "dauercollect/platform/"), True),
}


def layer_of(path: pathlib.Path) -> str | None:
    parts = path.relative_to(ROOT).parts
    if parts[0] == "include" and len(parts) > 2:
        return parts[2]
    if parts[0] == "src" and len(parts) > 1:
        return parts[1]
    return None


def main() -> int:
    violations = []
    checked = 0

    for path in sorted([*ROOT.glob("include/**/*.hpp"), *ROOT.glob("src/**/*.cpp")]):
        layer = layer_of(path)
        if layer is None:
            continue
        if layer not in RULES:
            violations.append(f"{path.relative_to(ROOT)}: camada '{layer}' sem regra em {__file__}")
            continue

        allowed, system_ok = RULES[layer]
        checked += 1
        for kind, header in INCLUDE.findall(path.read_text(encoding="utf-8")):
            if kind == '"':
                if not header.startswith(allowed):
                    violations.append(f"{path.relative_to(ROOT)}: {layer} nao pode incluir \"{header}\"")
            elif not STANDARD_HEADER.match(header) and not system_ok:
                violations.append(f"{path.relative_to(ROOT)}: {layer} nao pode incluir <{header}>")

    for violation in violations:
        print(violation)

    if violations:
        print(f"FALHOU: {len(violations)} violacao(oes) da regra de camadas")
        return 1

    print(f"ok: {checked} arquivos respeitam a regra de camadas")
    return 0


if __name__ == "__main__":
    sys.exit(main())
