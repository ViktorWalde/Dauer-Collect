#!/usr/bin/env bash
# Contrato MQTT contra um broker real (Mosquitto 2), em BROKER_HOST:1883.
#
# Os testes de unidade provam que os bytes seguem a especificacao como este projeto a leu;
# so um broker de verdade prova que a leitura estava certa.
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

: "${BROKER_HOST:?BROKER_HOST nao definido; rode por ci/run-local.sh mqtt}"

ci_log "esperando o broker em ${BROKER_HOST}"
for _ in $(seq 1 30); do
  mosquitto_pub -h "$BROKER_HOST" -t health -m ok >/dev/null 2>&1 && break
  sleep 1
done
mosquitto_pub -h "$BROKER_HOST" -t health -m ok >/dev/null 2>&1 || ci_fail "broker nao respondeu"

cmake --preset debug >/dev/null
cmake --build --preset debug
./scripts/mqtt-e2e-check.sh "$BROKER_HOST" 1883
