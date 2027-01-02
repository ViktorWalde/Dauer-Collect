#!/usr/bin/env bash
#
# End-to-end uplink verification against a real MQTT broker.
#
# Codec unit tests only prove that emitted bytes match the specification *as this project
# interpreted it*. Only a real broker proves the interpretation itself is right. Because
# the MQTT client here is handwritten, that distinction is practical, not theoretical.
#
# Usage: scripts/mqtt-e2e-check.sh [host] [port]
# Requires: mosquitto_sub and a compiled binary.

set -euo pipefail

readonly HOST="${1:-127.0.0.1}"
readonly PORT="${2:-1883}"
readonly APP="${DAUERCOLLECT_APP:-build/debug/dauercollect_app}"
readonly EXPECTED=6

work_dir=$(mktemp -d)
trap 'rm -rf "$work_dir"' EXIT

readonly JOURNAL="$work_dir/e2e.journal"
readonly RECEIVED="$work_dir/received.txt"

fail() {
  printf 'FAILED: %s\n' "$*" >&2
  exit 1
}

command -v mosquitto_sub >/dev/null 2>&1 || fail "mosquitto_sub not found"
[[ -x "$APP" ]] || fail "binary '$APP' not found; run cmake --workflow --preset debug"

printf 'subscribing to dauer/# on %s:%s\n' "$HOST" "$PORT"
timeout 60 mosquitto_sub -h "$HOST" -p "$PORT" -t 'dauer/#' -v -C "$EXPECTED" >"$RECEIVED" &
subscriber=$!
sleep 1

timeout 60 "$APP" \
  --broker-host "$HOST" --broker-port "$PORT" \
  --journal "$JOURNAL" --max-cycles 40 --cycle-interval-ms 50 \
  --fleet fazenda-norte --equipment colheitadeira-01

wait "$subscriber" || fail "broker did not deliver $EXPECTED messages before timeout"

received_count=$(wc -l <"$RECEIVED")
[[ "$received_count" -eq "$EXPECTED" ]] ||
  fail "expected $EXPECTED messages, received $received_count"

printf '\nreceived messages:\n'
cat "$RECEIVED"

# Contract topic: dauer/{fleet}/{equipment}.
grep -q '^dauer/fazenda-norte/colheitadeira-01 ' "$RECEIVED" ||
  fail "topic violates contract"

# Contract payload with the engine speed carried by the demo frames: 0x2EE0 in little-endian
# is 12000, which at 0.125 rpm/bit is 1500 rpm. Matching the exact value proves J1939
# decoding, serialization, and uplink agree end-to-end.
grep -qE '\{"spn":190,"raw_value":12000,"timestamp":"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3}Z","sequence":[0-9]+\}' \
  "$RECEIVED" || fail "payload violates contract"

# The queue may only acknowledge after PUBACK. If everything was delivered, nothing may
# remain pending -- any leftover here would mean `ack` happened without broker confirmation.
if [[ -s "$JOURNAL" ]] && grep -q '^P ' "$JOURNAL"; then
  remaining=$(grep -c '^P ' "$JOURNAL")
  acknowledged=$(grep -c '^A$' "$JOURNAL" || true)
  [[ "$acknowledged" -ge "$remaining" ]] ||
    fail "journal still has unacknowledged records after full delivery"
fi

printf '\nOK: topic, payload, and queue acknowledgment match against a real broker\n'
