#!/usr/bin/env python3
"""Base de compilacao (compile_commands.json) coerente: cada fonte uma vez, um so padrao de C++.

Fonte repetida: o clang-tidy analisa um arquivo uma vez por entrada dele na base. Uma fonte
comum a varios alvos (como fuzz/support/standalone_main.cpp, que entrava em cada alvo de
fuzz) e compilada e analisada N vezes: foi o arquivo mais lento do job static, 7 x ~11 s.
Fonte comum vira biblioteca (OBJECT ou STATIC) e entra uma vez.

Padrao unico: o C++23 vem de `target_compile_features(dauercollect PUBLIC cxx_std_23)`. Alvo
que nao herda isso compila no padrao do compilador, que muda de versao para versao (C++20 no
GCC 16 do host, C++17 no GCC 14 da CI): o host aprova e a CI reprova, ou o contrario.

Uso: python3 -I ci/checks/compile_db.py build/debug/compile_commands.json
"""

import collections
import json
import pathlib
import shlex
import sys


def standard_of(entry: dict) -> str:
    arguments = entry.get("arguments") or shlex.split(entry["command"])
    flags = sorted({argument for argument in arguments if argument.startswith("-std=")})
    return " ".join(flags) or "(sem -std=)"


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__.strip().splitlines()[-1], file=sys.stderr)
        return 2
    database = pathlib.Path(sys.argv[1])
    entries = json.loads(database.read_text(encoding="utf-8"))
    if not entries:
        print(f"reprovado: {database} vazio", file=sys.stderr)
        return 1
    failures = 0

    counts = collections.Counter(
        str(pathlib.Path(entry["directory"], entry["file"]).resolve()) for entry in entries
    )
    for path, count in sorted(counts.items()):
        if count > 1:
            print(f"{path}: {count} entradas (compilado e analisado {count} vezes)")
            failures += 1

    by_standard = collections.defaultdict(list)
    for entry in entries:
        by_standard[standard_of(entry)].append(entry["file"])
    if len(by_standard) > 1:
        # Desempate pelo nome: a saida nao depende da ordem das entradas na base.
        groups = sorted(by_standard.items(), key=lambda item: (len(item[1]), item[0]))
        for standard, files in groups:
            sample = ", ".join(sorted(files)[:3])
            print(f"{standard}: {len(files)} entrada(s), por exemplo {sample}")
        failures += 1

    if failures:
        print(f"reprovado: {failures} problema(s) em {database}", file=sys.stderr)
        return 1
    (standard,) = by_standard
    print(f"ok: {len(counts)} fontes, cada uma uma vez, todas com {standard}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
