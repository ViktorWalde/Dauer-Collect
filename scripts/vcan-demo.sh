#!/usr/bin/env bash
#
# End-to-end demo without hardware: virtual CAN interface, real J1939 frames on the bus,
# containerized MQTT broker, and the collector in between.
#
# Usage:
#   sudo scripts/vcan-demo.sh setup     # creates vcan0 (once per boot; requires root)
#   scripts/vcan-demo.sh run            # starts broker, injects frames, and collects
#   scripts/vcan-demo.sh offline        # same, with the broker down during collection
#   sudo scripts/vcan-demo.sh teardown  # removes vcan0
#
# Requires: can-utils, docker (or local mosquitto on port 1883), and a compiled binary.

set -euo pipefail

readonly INTERFACE="${DAUERCOLLECT_CAN_INTERFACE:-vcan0}"
readonly BROKER_CONTAINER="dauercollect-mosquitto"
readonly APP="${DAUERCOLLECT_APP:-build/debug/dauercollect_app}"
readonly JOURNAL="${DAUERCOLLECT_JOURNAL:-/tmp/dauercollect-demo.journal}"

# J1939 frames from a running engine. Values match the simulated source so output from both
# sources is comparable byte-for-byte.
#
#   0CF00400 = EEC1  (61444): torque 25%, speed 1500 rpm (0x2EE0 * 0.125)
#   18FEEE00 = ET1   (65262): coolant 85 C (0x7D - 40), fuel 40 C
#   18FEF200 = LFE   (65266): fuel rate 20 L/h (0x0190 * 0.05)
#   18FEFC00 = DD    (65276): fuel level 75% (0xBB * 0.4)
readonly FRAMES=(
  "0CF00400#FF7D96E02E00FFFF"
  "18FEEE00#7D50FFFFFFFFFFFF"
  "18FEF200#9001FFFFFFFFFFFF"
  "18FEFC00#FFBBFFFFFFFFFFFF"
)

log() { printf '\n== %s ==\n' "$*"; }

require_command() {
  command -v "$1" >/dev/null 2>&1 || {
    printf 'missing command: %s\n' "$1" >&2
    exit 1
  }
}

setup() {
  require_command ip
  modprobe vcan
  ip link show "$INTERFACE" >/dev/null 2>&1 || ip link add dev "$INTERFACE" type vcan
  ip link set up "$INTERFACE"
  log "interface $INTERFACE ready"
  ip -brief link show "$INTERFACE"
}

teardown() {
  ip link delete "$INTERFACE" 2>/dev/null || true
  log "interface $INTERFACE removed"
}

start_broker() {
  require_command docker
  docker rm -f "$BROKER_CONTAINER" >/dev/null 2>&1 || true
  docker run -d --rm --name "$BROKER_CONTAINER" -p 1883:1883 eclipse-mosquitto:2 \
    sh -c "printf 'listener 1883\nallow_anonymous true\n' > /m.conf; exec mosquitto -c /m.conf" \
    >/dev/null
  sleep 2
  log "MQTT broker up at 127.0.0.1:1883"
}

stop_broker() {
  docker rm -f "$BROKER_CONTAINER" >/dev/null 2>&1 || true
}

# Inject frames in a loop at roughly the cadence of a live bus.
inject_frames() {
  local rounds="$1"

  for ((round = 0; round < rounds; ++round)); do
    for frame in "${FRAMES[@]}"; do
      cansend "$INTERFACE" "$frame"
      sleep 0.1
    done
  done
}

check_ready() {
  require_command cansend
  ip link show "$INTERFACE" >/dev/null 2>&1 || {
    printf 'interface %s does not exist; run: sudo %s setup\n' "$INTERFACE" "$0" >&2
    exit 1
  }
  [[ -x "$APP" ]] || {
    printf 'binary %s not found; run: cmake --workflow --preset debug\n' "$APP" >&2
    exit 1
  }
}

run() {
  check_ready
  rm -f "$JOURNAL"
  start_broker
  trap stop_broker EXIT

  log "subscribing to dauer/# and injecting frames on $INTERFACE"
  mosquitto_sub -h 127.0.0.1 -t 'dauer/#' -v -C 24 &
  local subscriber=$!
  sleep 1

  inject_frames 8 &
  local injector=$!

  "$APP" --source socketcan --can-interface "$INTERFACE" --journal "$JOURNAL" \
    --max-cycles 60 --cycle-interval-ms 50 &
  local collector=$!

  wait "$subscriber" || true
  kill "$injector" "$collector" 2>/dev/null || true
  wait "$injector" "$collector" 2>/dev/null || true

  log "done: journal at $JOURNAL"
}

# The core scenario behind this project: the broker drops mid-collection, the queue grows
# on disk, and when the broker returns the backlog drains in order with no losses or
# reordering.
offline() {
  check_ready
  rm -f "$JOURNAL"
  stop_broker
  trap stop_broker EXIT

  log "broker OFFLINE: collector must buffer to disk without crashing"
  inject_frames 5 &
  local injector=$!
  "$APP" --source socketcan --can-interface "$INTERFACE" --journal "$JOURNAL" \
    --max-cycles 40 --cycle-interval-ms 50 || true
  kill "$injector" 2>/dev/null || true
  wait "$injector" 2>/dev/null || true

  # Count `push` lines rather than total file lines: a journal also holds acknowledgment
  # records, so `wc -l` only matches while the broker was offline the entire time.
  local pending
  pending=$(grep -c '^P ' "$JOURNAL" 2>/dev/null || true)
  pending=${pending:-0}
  log "buffered on disk: $pending record(s)"

  # Without frames on the bus there is no backlog to demonstrate, and `mosquitto_sub -C 0`
  # would block forever. An idle interface is a bench setup error, not a test outcome.
  if [[ "$pending" -eq 0 ]]; then
    printf 'nothing collected from %s; is the interface receiving frames?\n' "$INTERFACE" >&2
    exit 1
  fi

  log "broker back online: backlog must drain in order"
  start_broker
  mosquitto_sub -h 127.0.0.1 -t 'dauer/#' -C "$pending" &
  local subscriber=$!
  sleep 1

  "$APP" --source socketcan --can-interface "$INTERFACE" --journal "$JOURNAL" \
    --max-cycles 20 --cycle-interval-ms 50 --max-readings 500 || true

  wait "$subscriber" || true
  log "done: no acknowledged reading was lost"
}

case "${1:-}" in
  setup) setup ;;
  teardown) teardown ;;
  run) run ;;
  offline) offline ;;
  *)
    printf 'usage: %s {setup|run|offline|teardown}\n' "$0" >&2
    exit 1
    ;;
esac
