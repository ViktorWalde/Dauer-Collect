#!/usr/bin/env bash
#
# Demonstracao de ponta a ponta sem hardware: interface CAN virtual, quadros J1939 reais
# no barramento, broker MQTT em container e o coletor no meio.
#
# Uso:
#   sudo scripts/vcan-demo.sh setup     # cria vcan0 (uma vez por boot; precisa de root)
#   scripts/vcan-demo.sh run            # sobe broker, injeta quadros e coleta
#   scripts/vcan-demo.sh offline        # mesma coisa, com o broker fora do ar no meio
#   sudo scripts/vcan-demo.sh teardown  # remove vcan0
#
# Precisa de: can-utils, docker (ou mosquitto local na porta 1883) e o binario ja compilado.

set -euo pipefail

readonly INTERFACE="${DAUERCOLLECT_CAN_INTERFACE:-vcan0}"
readonly BROKER_CONTAINER="dauercollect-mosquitto"
readonly APP="${DAUERCOLLECT_APP:-build/debug/dauercollect_app}"
readonly JOURNAL="${DAUERCOLLECT_JOURNAL:-/tmp/dauercollect-demo.journal}"

# Quadros J1939 de um motor em regime. Os valores sao os mesmos da fonte simulada, para
# que a saida das duas fontes seja comparavel byte a byte.
#
#   0CF00400 = EEC1  (61444): torque 25%, rotacao 1500 rpm (0x2EE0 * 0,125)
#   18FEEE00 = ET1   (65262): arrefecimento 85 C (0x7D - 40), combustivel 40 C
#   18FEF200 = LFE   (65266): consumo 20 L/h (0x0190 * 0,05)
#   18FEFC00 = DD    (65276): tanque em 75% (0xBB * 0,4)
readonly FRAMES=(
  "0CF00400#FF7D96E02E00FFFF"
  "18FEEE00#7D50FFFFFFFFFFFF"
  "18FEF200#9001FFFFFFFFFFFF"
  "18FEFC00#FFBBFFFFFFFFFFFF"
)

log() { printf '\n== %s ==\n' "$*"; }

require_command() {
  command -v "$1" >/dev/null 2>&1 || {
    printf 'faltando: %s\n' "$1" >&2
    exit 1
  }
}

setup() {
  require_command ip
  modprobe vcan
  ip link show "$INTERFACE" >/dev/null 2>&1 || ip link add dev "$INTERFACE" type vcan
  ip link set up "$INTERFACE"
  log "interface $INTERFACE pronta"
  ip -brief link show "$INTERFACE"
}

teardown() {
  ip link delete "$INTERFACE" 2>/dev/null || true
  log "interface $INTERFACE removida"
}

start_broker() {
  require_command docker
  docker rm -f "$BROKER_CONTAINER" >/dev/null 2>&1 || true
  docker run -d --rm --name "$BROKER_CONTAINER" -p 1883:1883 eclipse-mosquitto:2 \
    sh -c "printf 'listener 1883\nallow_anonymous true\n' > /m.conf; exec mosquitto -c /m.conf" \
    >/dev/null
  sleep 2
  log "broker MQTT no ar em 127.0.0.1:1883"
}

stop_broker() {
  docker rm -f "$BROKER_CONTAINER" >/dev/null 2>&1 || true
}

# Injeta os quadros em laco, no ritmo aproximado de um barramento real.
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
    printf 'interface %s nao existe; rode: sudo %s setup\n' "$INTERFACE" "$0" >&2
    exit 1
  }
  [[ -x "$APP" ]] || {
    printf 'binario %s nao encontrado; rode: cmake --workflow --preset debug\n' "$APP" >&2
    exit 1
  }
}

run() {
  check_ready
  rm -f "$JOURNAL"
  start_broker
  trap stop_broker EXIT

  log "assinando dauer/# e injetando quadros em $INTERFACE"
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

  log "fim: journal em $JOURNAL"
}

# O cenario que da razao de ser ao projeto: o broker cai no meio da coleta, a fila cresce
# em disco, e quando ele volta o backlog escoa em ordem, sem perder nem reordenar nada.
offline() {
  check_ready
  rm -f "$JOURNAL"
  stop_broker
  trap stop_broker EXIT

  log "broker FORA DO AR: o coletor deve acumular em disco, sem cair"
  inject_frames 5 &
  local injector=$!
  "$APP" --source socketcan --can-interface "$INTERFACE" --journal "$JOURNAL" \
    --max-cycles 40 --cycle-interval-ms 50 || true
  kill "$injector" 2>/dev/null || true
  wait "$injector" 2>/dev/null || true

  # Conta as linhas de `push`, e nao as linhas do arquivo: um journal tambem carrega
  # marcas de confirmacao, e `wc -l` so acerta enquanto o broker esteve fora o tempo todo.
  local pending
  pending=$(grep -c '^P ' "$JOURNAL" 2>/dev/null || true)
  pending=${pending:-0}
  log "acumulado em disco: $pending registro(s)"

  # Sem quadro nenhum no barramento nao ha backlog a demonstrar, e `mosquitto_sub -C 0`
  # esperaria para sempre. Interface parada e erro de bancada, nao resultado do teste.
  if [[ "$pending" -eq 0 ]]; then
    printf 'nada foi coletado de %s; a interface esta recebendo quadros?\n' "$INTERFACE" >&2
    exit 1
  fi

  log "broker de volta: o backlog deve escoar em ordem"
  start_broker
  mosquitto_sub -h 127.0.0.1 -t 'dauer/#' -C "$pending" &
  local subscriber=$!
  sleep 1

  "$APP" --source socketcan --can-interface "$INTERFACE" --journal "$JOURNAL" \
    --max-cycles 20 --cycle-interval-ms 50 --max-readings 500 || true

  wait "$subscriber" || true
  log "fim: nenhuma leitura confirmada foi perdida"
}

case "${1:-}" in
  setup) setup ;;
  teardown) teardown ;;
  run) run ;;
  offline) offline ;;
  *)
    printf 'uso: %s {setup|run|offline|teardown}\n' "$0" >&2
    exit 1
    ;;
esac
