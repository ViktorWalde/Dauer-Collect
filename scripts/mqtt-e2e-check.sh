#!/usr/bin/env bash
#
# Verificacao de ponta a ponta do uplink contra um broker MQTT de verdade.
#
# Existe porque teste de unidade de codec prova que os bytes estao certos segundo a
# especificacao *como este projeto a leu*. Só um broker real prova que a leitura estava
# certa. Como o cliente MQTT aqui e escrito a mao, essa distincao nao e teorica.
#
# Uso: scripts/mqtt-e2e-check.sh [host] [porta]
# Precisa de: mosquitto_sub e o binario ja compilado.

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
  printf 'FALHOU: %s\n' "$*" >&2
  exit 1
}

command -v mosquitto_sub >/dev/null 2>&1 || fail "mosquitto_sub nao encontrado"
[[ -x "$APP" ]] || fail "binario '$APP' nao encontrado; rode cmake --workflow --preset debug"

printf 'assinando dauer/# em %s:%s\n' "$HOST" "$PORT"
timeout 60 mosquitto_sub -h "$HOST" -p "$PORT" -t 'dauer/#' -v -C "$EXPECTED" >"$RECEIVED" &
subscriber=$!
sleep 1

timeout 60 "$APP" \
  --broker-host "$HOST" --broker-port "$PORT" \
  --journal "$JOURNAL" --max-cycles 40 --cycle-interval-ms 50 \
  --fleet fazenda-norte --equipment colheitadeira-01

wait "$subscriber" || fail "o broker nao entregou $EXPECTED mensagens no prazo"

received_count=$(wc -l <"$RECEIVED")
[[ "$received_count" -eq "$EXPECTED" ]] ||
  fail "esperava $EXPECTED mensagens, chegaram $received_count"

printf '\nmensagens recebidas:\n'
cat "$RECEIVED"

# Topico do contrato: dauer/{fleet}/{equipment}.
grep -q '^dauer/fazenda-norte/colheitadeira-01 ' "$RECEIVED" ||
  fail "topico fora do contrato"

# Payload do contrato, com a rotacao que os quadros de demonstracao carregam: 0x2EE0 em
# little-endian e 12000, que a 0,125 rpm/bit sao 1500 rpm. Casar o valor exato prova que a
# decodificacao J1939, a serializacao e o uplink concordam de ponta a ponta.
grep -qE '\{"spn":190,"raw_value":12000,"timestamp":"[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}\.[0-9]{3}Z","sequence":[0-9]+\}' \
  "$RECEIVED" || fail "payload fora do contrato"

# A fila so pode confirmar depois do PUBACK. Se tudo foi entregue, nada pode ter ficado
# pendente -- um residuo aqui significaria `ack` acontecendo sem confirmacao do broker.
if [[ -s "$JOURNAL" ]] && grep -q '^P ' "$JOURNAL"; then
  remaining=$(grep -c '^P ' "$JOURNAL")
  acknowledged=$(grep -c '^A$' "$JOURNAL" || true)
  [[ "$acknowledged" -ge "$remaining" ]] ||
    fail "journal ficou com registro nao confirmado apos entrega completa"
fi

printf '\nOK: topico, payload e confirmacao de fila conferem contra um broker real\n'
