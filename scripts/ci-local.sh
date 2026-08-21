#!/usr/bin/env bash
#
# Roda a matriz da CI aqui, no mesmo sistema que ela usaria.
#
# A CI executa em ubuntu-24.04, com o g++-14 e o clang do proprio distro (18). Uma maquina
# de desenvolvimento raramente e essa: em Debian 13, por exemplo, o clang e o 19, e o
# mesmo arquivo pode passar aqui e reprovar la -- que e exatamente o tipo de divergencia
# que a CI existe para pegar. Este script tira a diferenca do caminho: tudo roda dentro de
# um container ubuntu:24.04, e o host so precisa de docker.
#
# Uso:
#   scripts/ci-local.sh              # a matriz inteira, na ordem da CI
#   scripts/ci-local.sh gates        # so os portoes estaticos
#   scripts/ci-local.sh debug mqtt   # os jobs listados, nessa ordem
#
# Jobs: debug, debug-clang, release, sanitizers, gates, mqtt
#
# Diferenca deliberada em relacao a CI: ela enxerga o commit que foi enviado, e este
# script enxerga a arvore de trabalho. E o que torna util rodar antes de commitar; para
# conferir exatamente o que foi enviado, rode com a arvore limpa.

set -euo pipefail

readonly IMAGE="dauercollect-ci:ubuntu-24.04"
readonly NETWORK="dauercollect-ci-net"
readonly BROKER="dauercollect-ci-mosquitto"
readonly REPOSITORY_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly WORKFLOW="${REPOSITORY_ROOT}/.github/workflows/ci.yml"

readonly ALL_JOBS=(debug debug-clang release sanitizers gates mqtt)

log() { printf '\n== %s ==\n' "$*"; }
fail() {
  printf 'FALHOU: %s\n' "$*" >&2
  exit 1
}

# As versoes das ferramentas estaticas saem do proprio workflow, e nao de uma copia aqui.
# Duas listas de versao que podem divergir dariam a este script a chance de aprovar o que
# a CI reprova, que e o unico jeito de ele ser pior do que inutil.
[[ -f "$WORKFLOW" ]] || fail "workflow nao encontrado em '$WORKFLOW'"

read_pinned_version() {
  local key="$1" value
  value=$(sed -n "s/^[[:space:]]*${key}:[[:space:]]*\([^[:space:]#]*\).*/\1/p" "$WORKFLOW" | head -1)
  [[ -n "$value" ]] || fail "nao consegui ler ${key} de ${WORKFLOW}"
  printf '%s' "$value"
}

CLANG_FORMAT_VERSION=$(read_pinned_version CLANG_FORMAT_VERSION)
CLANG_TIDY_VERSION=$(read_pinned_version CLANG_TIDY_VERSION)
readonly CLANG_FORMAT_VERSION CLANG_TIDY_VERSION

command -v docker >/dev/null 2>&1 || fail "docker nao encontrado no PATH"
docker info >/dev/null 2>&1 ||
  fail "docker nao respondeu; o servico esta no ar e seu usuario esta no grupo 'docker'?"

# Imagem construida uma vez e reaproveitada. A alternativa -- instalar a toolchain a cada
# job -- somaria minutos de apt a cada execucao e desencorajaria rodar o script, que e o
# oposto do que ele serve.
build_image() {
  log "preparando a imagem ${IMAGE} (so na primeira vez, ou apos mudanca de versao)"

  docker build --quiet --tag "$IMAGE" - >/dev/null <<DOCKERFILE
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq && apt-get install -y -qq \\
      ninja-build g++-14 libstdc++-14-dev clang cmake \\
      python3-venv mosquitto-clients ca-certificates \\
 && rm -rf /var/lib/apt/lists/*
# O CMakeLists descobre a instalacao de GCC perguntando ao \`g++\`, e e dela que o clang
# tira headers e libstdc++. Apontar \`g++\` para a 14 mantem os dois compiladores sobre a
# mesma stdlib, como a CI faz.
RUN update-alternatives --install /usr/bin/g++ g++ /usr/bin/g++-14 100
# As ferramentas estaticas vem de wheel do PyPI, em versao fixa, e nao do que o Ubuntu
# empacota: clang-format quebra trailing return type de um jeito em 18 e de outro em 19+,
# e clang-tidy ganha checks a cada versao com WarningsAsErrors ligado.
RUN python3 -m venv /static-tools \\
 && /static-tools/bin/pip install --quiet \\
      "clang-format==${CLANG_FORMAT_VERSION}" "clang-tidy==${CLANG_TIDY_VERSION}"
ENV PATH="/static-tools/bin:\${PATH}"
DOCKERFILE
}

# A arvore entra por tar, sem `build/` nem `.git/`: montar o diretorio direto faria o
# container escrever em `build/` com outra toolchain e invalidar o cache de quem estiver
# desenvolvendo no host -- em Debian 13, com clang 19, seria um reconfigure a cada volta.
run_in_container() {
  local description="$1" script="$2"
  shift 2

  docker run --rm --init "$@" \
    --volume "${REPOSITORY_ROOT}:/repo:ro" \
    --workdir /work \
    "$IMAGE" \
    bash -c "
      set -euo pipefail
      mkdir -p /work
      tar -C /repo --exclude=./build --exclude=./.git -cf - . | tar -C /work -xf -
      ${script}
    " || fail "$description"
}

job_workflow() {
  local preset="$1" description="$2"
  log "$description"
  run_in_container "$description" "cmake --workflow --preset ${preset}"
}

job_gates() {
  log "portoes estaticos (clang-format ${CLANG_FORMAT_VERSION} + clang-tidy ${CLANG_TIDY_VERSION})"
  run_in_container "portoes estaticos" \
    "cmake --preset debug >/dev/null && cmake --build --preset debug-gates"
}

# O broker sobe numa rede propria do docker, e nao na porta 1883 do host: em uma maquina
# de desenvolvimento essa porta costuma ja estar ocupada -- por um mosquitto local ou pela
# bancada do vcan-demo.sh -- e o job pediria para o desenvolvedor desligar as coisas dele
# para poder rodar.
stop_broker() {
  docker rm -f "$BROKER" >/dev/null 2>&1 || true
  docker network rm "$NETWORK" >/dev/null 2>&1 || true
}

job_mqtt() {
  log "uplink contra broker MQTT real"

  docker network create "$NETWORK" >/dev/null 2>&1 || true
  docker rm -f "$BROKER" >/dev/null 2>&1 || true

  # A imagem oficial do Mosquitto 2 so aceita conexao anonima de fora com configuracao
  # explicita, igual ao que a CI precisa fazer no container do servico.
  docker run -d --rm --name "$BROKER" --network "$NETWORK" eclipse-mosquitto:2 \
    sh -c "printf 'listener 1883\nallow_anonymous true\n' > /m.conf; exec mosquitto -c /m.conf" \
    >/dev/null

  # EXIT, e nao RETURN: o job termina por `fail`, que chama `exit`, e `exit` nao dispara
  # trap de RETURN. Com RETURN aqui, um job que reprovasse deixaria o broker e a rede
  # rodando na maquina -- justamente depois de uma falha, quando quem rodou vai investigar
  # e nao espera encontrar lixo de fundo.
  trap stop_broker EXIT

  run_in_container "uplink contra broker MQTT real" \
    "for _ in \$(seq 1 30); do mosquitto_pub -h ${BROKER} -t health -m ok >/dev/null 2>&1 && break; sleep 1; done
     cmake --preset debug >/dev/null
     cmake --build --preset debug >/dev/null
     ./scripts/mqtt-e2e-check.sh ${BROKER} 1883" \
    --network "$NETWORK"

  # No caminho feliz a limpeza acontece agora, e nao no fim do processo: `ci-local.sh mqtt
  # debug` nao deve segurar o broker durante os jobs seguintes.
  stop_broker
  trap - EXIT
}

run_job() {
  case "$1" in
    debug) job_workflow debug "gcc / debug" ;;
    debug-clang) job_workflow debug-clang "clang / debug" ;;
    release) job_workflow release "gcc / release" ;;
    sanitizers) job_workflow debug-asan "address + undefined sanitizer" ;;
    gates) job_gates ;;
    mqtt) job_mqtt ;;
    *)
      printf 'job desconhecido: %s\njobs: %s\n' "$1" "${ALL_JOBS[*]}" >&2
      exit 1
      ;;
  esac
}

main() {
  local jobs=("$@")
  [[ ${#jobs[@]} -gt 0 ]] || jobs=("${ALL_JOBS[@]}")

  # Valida os nomes antes de construir a imagem: um erro de digitacao nao deve custar o
  # download da toolchain para so entao reclamar.
  local job
  for job in "${jobs[@]}"; do
    if [[ ! " ${ALL_JOBS[*]} " == *" ${job} "* ]]; then
      printf 'job desconhecido: %s\njobs: %s\n' "$job" "${ALL_JOBS[*]}" >&2
      exit 1
    fi
  done

  build_image

  for job in "${jobs[@]}"; do
    run_job "$job"
  done

  log "todos os jobs passaram: ${jobs[*]}"
}

main "$@"
