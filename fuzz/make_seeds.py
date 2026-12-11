#!/usr/bin/env python3
"""Gera o corpus semente dos alvos de fuzz em fuzz/corpus/<alvo>/seed-*.

Deterministico: rodar de novo produz os mesmos bytes, entao o diff do git mostra so o que
mudou de proposito. Arquivos que nao comecam com `seed-` sao achados do fuzzer (minimizados
com `-minimize_crash=1` do libFuzzer) e este script nunca os toca.

Uso: python3 fuzz/make_seeds.py
"""

import pathlib
import struct
import zlib

ROOT = pathlib.Path(__file__).resolve().parent / "corpus"


def write(target: str, name: str, data: bytes) -> None:
    directory = ROOT / target
    directory.mkdir(parents=True, exist_ok=True)
    (directory / f"seed-{name}").write_bytes(data)


def clean_seeds() -> None:
    for path in ROOT.glob("*/seed-*"):
        path.unlink()


def record(fleet="fazenda-norte", equipment="colheitadeira-01", spn=190, raw=12000,
           timestamp="2026-07-07T12:34:56.789Z", sequence=42) -> str:
    return (f'{{"fleet":"{fleet}","equipment":"{equipment}","spn":{spn},'
            f'"raw_value":{raw},"timestamp":"{timestamp}","sequence":{sequence}}}')


def push_line(payload: str) -> str:
    # O CRC-32 do zlib e o mesmo do projeto: polinomio refletido 0xEDB88320, valor inicial e
    # xor final 0xFFFFFFFF. O alvo `platform` confere essa equivalencia a cada execucao.
    return f"P {zlib.crc32(payload.encode()):08x} {payload}\n"


def journal_record_seeds() -> None:
    canonical = record()
    write("journal_record", "canonical", canonical.encode())
    write("journal_record", "whitespace", b' { "fleet" : "a" ,\t"equipment":"b","spn":0,'
          b'"raw_value":0,"timestamp":"1970-01-01T00:00:00.000Z","sequence":0 }\r\n')
    write("journal_record", "reordered", ('{"sequence":1,"timestamp":"2026-07-07T12:34:56.789Z",'
          '"raw_value":18446744073709551615,"spn":4294967295,"equipment":"x","fleet":"y"}').encode())
    write("journal_record", "duplicate-key", (canonical[:-1] + ',"spn":1}').encode())
    write("journal_record", "unknown-key", (canonical[:-1] + ',"extra":1}').encode())
    write("journal_record", "missing-key", canonical.replace(',"sequence":42', "").encode())
    write("journal_record", "escape", record(fleet='a\\"b').encode())
    write("journal_record", "leading-zero", record(raw="007").encode())
    write("journal_record", "fraction", record(raw="1.5").encode())
    write("journal_record", "spn-overflow", record(spn=4294967296).encode())
    write("journal_record", "raw-overflow", record(raw=18446744073709551616).encode())
    write("journal_record", "bad-identity", record(equipment="a/b").encode())
    write("journal_record", "bad-timestamp", record(timestamp="2026-07-07T12:34:56Z").encode())
    write("journal_record", "nested", record(raw='{"a":1}').encode())


# Limites do contrato do instante, em ms desde a epoch: o que `Timestamp` (nanossegundos em
# 64 bits na libstdc++) representa, de 1677-09-21 a 2262-04-11.
MIN_MS = -9_223_372_036_854
MAX_MS = 9_223_372_036_854
TIMESTAMP_SPAN = MAX_MS - MIN_MS + 1


def roundtrip_input(fleet: bytes, equipment: bytes, spn: int, raw: int, offset: int,
                    sequence: int, tail: bytes) -> bytes:
    return (bytes([len(fleet)]) + fleet + bytes([len(equipment)]) + equipment +
            struct.pack("<IQQQ", spn, raw, offset, sequence) + tail)


def reading_roundtrip_seeds() -> None:
    epoch = -MIN_MS
    reference = epoch + 1_783_427_696_789  # 2026-07-07T12:34:56.789Z
    write("reading_roundtrip", "reference",
          roundtrip_input(b"fazenda", b"colheitadeira", 190, 12000, reference, 42,
                          b"2026-07-07T12:34:56.789Z"))
    write("reading_roundtrip", "range-min",
          roundtrip_input(b"a", b"b", 0, 0, 0, 0, b"0000-01-01T00:00:00.000Z"))
    write("reading_roundtrip", "range-max",
          roundtrip_input(b"z", b"z", 0xFFFFFFFF, 2**64 - 1, TIMESTAMP_SPAN - 1, 2**64 - 1,
                          b"9999-12-31T23:59:59.999Z"))
    write("reading_roundtrip", "before-epoch",
          roundtrip_input(b"x", b"y", 1, 1, epoch - 1, 1, b"1969-12-31T23:59:59.999Z"))
    for name, text in [("leap-second", "2026-06-30T23:59:60.000Z"),
                       ("feb-30", "2026-02-30T00:00:00.000Z"),
                       ("hour-24", "2026-07-07T24:00:00.000Z"),
                       ("one-digit-month", "2026-7-07T12:34:56.7890Z"),
                       ("plus-year", "+026-07-07T12:34:56.789Z"),
                       ("space-pad", "2026-07-07T12:34: 6.789Z")]:
        write("reading_roundtrip", name,
              roundtrip_input(b"a", b"b", 0, 0, epoch, 0, text.encode()))


def frame(identifier: int, length: int, data: bytes) -> bytes:
    return struct.pack("<IB", identifier, length) + data.ljust(8, b"\x00")


def j1939_seeds() -> None:
    write("j1939", "eec1", frame(0x0CF00400, 8, bytes([0xF0, 0x7D, 0x8C, 0xE0, 0x2E, 0, 0, 0xFF])))
    write("j1939", "et1", frame(0x18FEEE00, 8, bytes([0x5A, 0x46, 0, 0, 0, 0, 0, 0])))
    write("j1939", "efl-p1", frame(0x18FEEF00, 8, bytes([0, 0, 0xC8, 0x40, 0, 0, 0, 0])))
    write("j1939", "lfe", frame(0x18FEF200, 8, bytes([0x10, 0x01, 0, 0, 0, 0, 0, 0])))
    write("j1939", "dd", frame(0x18FEFC00, 8, bytes([0, 0x80, 0, 0, 0, 0, 0, 0])))
    write("j1939", "not-available", frame(0x0CF00400, 8, bytes([0xFF] * 8)))
    write("j1939", "sensor-error", frame(0x0CF00400, 8, bytes([0, 0, 0xFE, 0x00, 0xFE, 0, 0, 0])))
    write("j1939", "short-frame", frame(0x0CF00400, 3, bytes([1, 2, 3])))
    write("j1939", "oversized-length", frame(0x0CF00400, 255, bytes(range(8))))
    write("j1939", "pdu1", frame(0x18EAFF00, 8, bytes(8)))
    write("j1939", "all-bits", frame(0xFFFFFFFF, 8, bytes(8)))


def mqtt_seeds() -> None:
    # Os mesmos bytes alimentam os decodificadores (crus) e, depois, os codificadores
    # (estruturados). `structured` esta alinhado com a ordem de leitura do alvo.
    structured = struct.pack("<IB", 300, 0) + struct.pack("<IB", 21, ord("t")) + \
        struct.pack("<H", 7) + b"\x05hello" + struct.pack("<HB", 60, 1) + \
        struct.pack("<IB", 12, ord("c")) + b"\x01" + struct.pack("<IB", 4, ord("u")) + \
        b"\x01" + struct.pack("<IB", 4, ord("p"))
    write("mqtt_codec", "structured", structured)
    write("mqtt_codec", "connack", bytes([0x20, 0x02, 0x00, 0x00]))
    write("mqtt_codec", "puback", bytes([0x40, 0x02, 0x12, 0x34]))
    write("mqtt_codec", "pingresp", bytes([0xD0, 0x00]))
    write("mqtt_codec", "varint-max", bytes([0xFF, 0xFF, 0xFF, 0x7F]))
    write("mqtt_codec", "varint-too-long", bytes([0xFF, 0xFF, 0xFF, 0xFF, 0x01]))
    write("mqtt_codec", "near-ceiling", struct.pack("<IB", 3, 1) + bytes(16))
    write("mqtt_codec", "topic-at-limit",
          struct.pack("<IB", 0, 0) + struct.pack("<IB", 0xFFFF, ord("a")) + bytes(8))


def journal_replay_seeds() -> None:
    lines = [push_line(record(sequence=n, raw=1000 + n)) for n in range(1, 4)]
    write("journal_replay", "empty", b"")
    write("journal_replay", "pending-only", "".join(lines).encode())
    write("journal_replay", "with-acks", (lines[0] + "A\n" + lines[1] + lines[2] + "A\n").encode())
    write("journal_replay", "all-acked", (lines[0] + "A\n").encode())
    write("journal_replay", "torn-tail", ("".join(lines) + lines[0][:30]).encode())
    write("journal_replay", "no-final-newline", ("".join(lines)).rstrip("\n").encode())
    bad = lines[1].replace("P ", "P 0", 1)[:2] + "00000000" + lines[1][10:]
    write("journal_replay", "bad-crc-middle", (lines[0] + bad + lines[2]).encode())
    write("journal_replay", "orphan-ack", ("A\n" + lines[0]).encode())
    write("journal_replay", "ack-without-pending", (lines[0] + "A\nA\n" + lines[1]).encode())
    write("journal_replay", "crlf", lines[0].replace("\n", "\r\n").encode())
    # Maior que o buffer de leitura do replay (64 KiB): uma linha atravessa a fronteira entre
    # duas chamadas de `read`, que e o caminho que corpus pequeno nunca alcanca.
    big = []
    sequence = 1
    while sum(len(line) for line in big) < 70_000:
        big.append(push_line(record(sequence=sequence, raw=sequence)))
        if sequence % 7 == 0:
            big.append("A\n")
        sequence += 1
    write("journal_replay", "crosses-read-buffer", "".join(big).encode())


def config_seeds() -> None:
    def argv(*arguments: str) -> bytes:
        return "\0".join(arguments).encode()

    write("config", "empty", b"")
    write("config", "help", argv("--help"))
    write("config", "full", argv("--source", "socketcan", "--can-interface", "can0", "--fleet", "f",
                                 "--equipment", "e", "--journal", "/tmp/q.journal",
                                 "--broker-host", "h", "--broker-port", "65535",
                                 "--client-id", "c", "--username", "u", "--password", "p",
                                 "--max-readings", "1", "--max-cycles", "0",
                                 "--cycle-interval-ms", "4294967295", "--debug", "--no-sync"))
    write("config", "port-overflow", argv("--broker-port", "65536"))
    write("config", "missing-value", argv("--fleet"))
    write("config", "unknown", argv("--flet", "x"))
    write("config", "zero-readings", argv("--max-readings", "0"))
    write("config", "bad-source", argv("--source", "serial"))


def platform_seeds() -> None:
    for name, text in [("zero", "0"), ("leading-zero", "007"), ("u64-max", "18446744073709551615"),
                       ("u64-overflow", "18446744073709551616"), ("hex", "deadBEEF"),
                       ("hex-too-long", "1ffffffff"), ("minus", "-1"), ("plus", "+1"),
                       ("u16-max", "65535"), ("u16-overflow", "65536"), ("suffix", "12abc"),
                       ("crc-check", "123456789")]:
        write("platform", name, text.encode())


def main() -> None:
    clean_seeds()
    journal_record_seeds()
    reading_roundtrip_seeds()
    j1939_seeds()
    mqtt_seeds()
    journal_replay_seeds()
    config_seeds()
    platform_seeds()


if __name__ == "__main__":
    main()
