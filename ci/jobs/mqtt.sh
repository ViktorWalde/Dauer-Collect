#!/usr/bin/env bash
# MQTT contract verification against a real broker (Mosquitto 2) at BROKER_HOST:1883.
#
# Unit tests prove the bytes match the spec as this project interpreted it; only a real
# broker proves the interpretation itself is right.
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

: "${BROKER_HOST:?BROKER_HOST not set; run via ci/run-local.sh mqtt}"

ci_log "waiting for broker at ${BROKER_HOST}"
for _ in $(seq 1 30); do
  mosquitto_pub -h "$BROKER_HOST" -t health -m ok >/dev/null 2>&1 && break
  sleep 1
done
mosquitto_pub -h "$BROKER_HOST" -t health -m ok >/dev/null 2>&1 || ci_fail "broker did not respond"

cmake --preset debug >/dev/null
cmake --build --preset debug
./scripts/mqtt-e2e-check.sh "$BROKER_HOST" 1883
