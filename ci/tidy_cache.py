"""Cache de resultado do clang-tidy, enderecado por conteudo.

O clang-tidy e o passo mais caro da CI: ~14 s por arquivo, quase tudo nos checks (o parse
leva ~1,3 s). O stamp do ninja ja evita refazer o que nao mudou, mas mora no build/ de um
container descartavel e some a cada execucao. Este cache guarda o veredito fora do container.

A chave cobre exatamente as entradas que o stamp do ninja ja declara como dependencia
(cmake/StaticAnalysis.cmake), e mais o que o stamp nao precisava declarar:

- o comando inteiro do clang-tidy e a saida de `clang-tidy --version`;
- o conteudo do arquivo analisado, de todo header do projeto e do .clang-tidy;
- a entrada do arquivo no compile_commands.json (flags, defines, diretorio).

So sucesso entra no cache. Um arquivo que reprova e analisado de novo a cada execucao, entao
o cache nunca transforma reprovacao em aprovacao. Qualquer erro do proprio cache (arquivo de
entrada ilegivel, diretorio sem escrita) cai para rodar o clang-tidy normalmente: o cache
pode deixar a CI mais lenta, nunca mudar o veredito.

Uso (montado pelo CMake quando DAUERCOLLECT_TIDY_CACHE_DIR esta definido):
  tidy_cache.py --cache-dir D --inputs-file F --source S --build-dir B -- clang-tidy ...
"""

import argparse
import hashlib
import json
import os
import subprocess
import sys
import tempfile

# Muda quando a composicao da chave muda: invalida tudo que foi gravado com a regra antiga.
SCHEMA = b"dauercollect-tidy-cache-1"


class CacheUnavailable(Exception):
    """O cache nao consegue decidir; a analise roda sem ele."""


def parse_arguments(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--cache-dir", required=True)
    parser.add_argument("--inputs-file", required=True)
    parser.add_argument("--source", required=True)
    parser.add_argument("--build-dir", required=True)
    parser.add_argument("command", nargs=argparse.REMAINDER)
    arguments = parser.parse_args(argv)
    command = arguments.command
    if command and command[0] == "--":
        command = command[1:]
    if not command:
        parser.error("falta o comando do clang-tidy depois de --")
    arguments.command = command
    return arguments


def compile_entries(build_dir, source):
    """Entradas do compile_commands.json que compilam `source`."""
    target = os.path.realpath(source)
    try:
        with open(os.path.join(build_dir, "compile_commands.json"), encoding="utf-8") as stream:
            database = json.load(stream)
    except (OSError, ValueError) as error:
        raise CacheUnavailable(f"compile_commands.json ilegivel: {error}") from error
    entries = [
        entry
        for entry in database
        if os.path.realpath(os.path.join(entry.get("directory", ""), entry["file"])) == target
    ]
    if not entries:
        raise CacheUnavailable(f"{source} fora do compile_commands.json")
    return entries


def cache_key(arguments):
    digest = hashlib.sha256()

    def feed(label, data):
        # Rotulo e tamanho antes de cada campo: dois conjuntos de entradas diferentes nunca
        # produzem a mesma sequencia de bytes.
        digest.update(label.encode() + b"\0" + len(data).to_bytes(8, "big") + data)

    feed("schema", SCHEMA)
    feed("argv", "\0".join(arguments.command).encode())

    try:
        version = subprocess.run(
            [arguments.command[0], "--version"], capture_output=True, check=True
        ).stdout
    except (OSError, subprocess.CalledProcessError) as error:
        raise CacheUnavailable(f"clang-tidy --version falhou: {error}") from error
    feed("version", version)

    try:
        with open(arguments.inputs_file, encoding="utf-8") as stream:
            inputs = {line.strip() for line in stream if line.strip()}
        inputs.add(os.path.realpath(arguments.source))
        for path in sorted(inputs):
            with open(path, "rb") as stream:
                feed("file:" + path, stream.read())
    except OSError as error:
        raise CacheUnavailable(f"entrada ilegivel: {error}") from error

    entries = compile_entries(arguments.build_dir, arguments.source)
    feed("compile", json.dumps(entries, sort_keys=True).encode())
    return digest.hexdigest()


def record(event, source):
    log = os.environ.get("TIDY_CACHE_LOG")
    if not log:
        return
    try:
        with open(log, "a", encoding="utf-8") as stream:
            stream.write(f"{event} {source}\n")
    except OSError:
        pass


def store(path, output):
    """Grava por arquivo temporario + rename: leitor concorrente ve tudo ou nada."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    descriptor, temporary = tempfile.mkstemp(dir=os.path.dirname(path), prefix=".tmp-")
    try:
        with os.fdopen(descriptor, "wb") as stream:
            stream.write(output)
        os.replace(temporary, path)
    except OSError:
        try:
            os.unlink(temporary)
        except OSError:
            pass
        raise


def main(argv):
    arguments = parse_arguments(argv)

    try:
        key = cache_key(arguments)
    except CacheUnavailable as reason:
        record("bypass", arguments.source)
        print(f"tidy_cache: sem cache para {arguments.source}: {reason}", file=sys.stderr)
        return subprocess.run(arguments.command, check=False).returncode

    entry = os.path.join(arguments.cache_dir, key[:2], key)
    try:
        with open(entry, "rb") as stream:
            output = stream.read()
        # Atualiza o mtime: a limpeza de ci/run-local.sh apaga o que ficou sem uso.
        os.utime(entry)
        record("hit", arguments.source)
        sys.stdout.buffer.write(output)
        return 0
    except OSError:
        pass

    # stderr passa direto, ao vivo; stdout e capturado para poder ser gravado.
    result = subprocess.run(arguments.command, stdout=subprocess.PIPE, check=False)
    sys.stdout.buffer.write(result.stdout)
    record("miss", arguments.source)
    if result.returncode == 0:
        try:
            store(entry, result.stdout)
        except OSError as error:
            print(f"tidy_cache: nao gravou {entry}: {error}", file=sys.stderr)
    return result.returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
