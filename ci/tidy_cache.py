"""Content-addressed result cache for clang-tidy.

clang-tidy is the most expensive CI step: ~14 s per file, mostly inside checks (parsing
takes ~1.3 s). Ninja stamps already skip unchanged files, but they live inside build/ of an
ephemeral container and vanish after every run. This cache stores passing verdicts outside
the container.

The key covers the exact inputs already declared as Ninja stamp dependencies
(cmake/StaticAnalysis.cmake), plus what the stamp did not need to declare:

- the full clang-tidy command line and the output of `clang-tidy --version`;
- the contents of the analyzed source file, every project header, and .clang-tidy;
- the file's compile_commands.json entry (flags, defines, directory).

Only passing runs are cached. A failing file is re-analyzed on every run, so the cache can
never turn a failure into a pass. Any cache error (unreadable input, unwritable directory)
falls back to running clang-tidy normally: the cache can slow CI down, never change its
verdict.

Usage (wired by CMake when DAUERCOLLECT_TIDY_CACHE_DIR is set):
  tidy_cache.py --cache-dir D --inputs-file F --source S --build-dir B -- clang-tidy ...
"""

import argparse
import hashlib
import json
import os
import subprocess
import sys
import tempfile

# Bump whenever key composition changes to invalidate entries written under the old format.
SCHEMA = b"dauercollect-tidy-cache-1"


class CacheUnavailable(Exception):
    """The cache cannot decide; run the analysis without it."""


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
        parser.error("missing clang-tidy command after --")
    arguments.command = command
    return arguments


def compile_entries(build_dir, source):
    """Entries in compile_commands.json that compile `source`."""
    target = os.path.realpath(source)
    try:
        with open(os.path.join(build_dir, "compile_commands.json"), encoding="utf-8") as stream:
            database = json.load(stream)
    except (OSError, ValueError) as error:
        raise CacheUnavailable(f"unreadable compile_commands.json: {error}") from error
    entries = [
        entry
        for entry in database
        if os.path.realpath(os.path.join(entry.get("directory", ""), entry["file"])) == target
    ]
    if not entries:
        raise CacheUnavailable(f"{source} not found in compile_commands.json")
    return entries


def cache_key(arguments):
    digest = hashlib.sha256()

    def feed(label, data):
        # Prefix every field with its label and byte length so distinct input sets never
        # hash to the same byte stream.
        digest.update(label.encode() + b"\0" + len(data).to_bytes(8, "big") + data)

    feed("schema", SCHEMA)
    feed("argv", "\0".join(arguments.command).encode())

    try:
        version = subprocess.run(
            [arguments.command[0], "--version"], capture_output=True, check=True
        ).stdout
    except (OSError, subprocess.CalledProcessError) as error:
        raise CacheUnavailable(f"clang-tidy --version failed: {error}") from error
    feed("version", version)

    try:
        with open(arguments.inputs_file, encoding="utf-8") as stream:
            inputs = {line.strip() for line in stream if line.strip()}
        inputs.add(os.path.realpath(arguments.source))
        for path in sorted(inputs):
            with open(path, "rb") as stream:
                feed("file:" + path, stream.read())
    except OSError as error:
        raise CacheUnavailable(f"unreadable input: {error}") from error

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
    """Write via temp file + atomic rename so concurrent readers see all or nothing."""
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
        print(f"tidy_cache: bypassing cache for {arguments.source}: {reason}", file=sys.stderr)
        return subprocess.run(arguments.command, check=False).returncode

    entry = os.path.join(arguments.cache_dir, key[:2], key)
    try:
        with open(entry, "rb") as stream:
            output = stream.read()
        # Refresh mtime: ci/run-local.sh prunes stale unused entries.
        os.utime(entry)
        record("hit", arguments.source)
        sys.stdout.buffer.write(output)
        return 0
    except OSError:
        pass

    # Let stderr stream live; capture stdout so it can be stored in the cache.
    result = subprocess.run(arguments.command, stdout=subprocess.PIPE, check=False)
    sys.stdout.buffer.write(result.stdout)
    record("miss", arguments.source)
    if result.returncode == 0:
        try:
            store(entry, result.stdout)
        except OSError as error:
            print(f"tidy_cache: failed to write {entry}: {error}", file=sys.stderr)
    return result.returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
