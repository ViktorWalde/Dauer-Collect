#!/usr/bin/env bash
#
# Roda jobs da CI dentro da imagem fixada (ci/image). E o mesmo ponto de entrada no host e no
# GitHub Actions: o workflow so constroi a imagem e chama este script. Por isso nao existe
# "passa aqui e reprova la" por diferenca de toolchain ou de passo.
#
# Uso:
#   ci/run-local.sh quick            # static + gcc-debug: antes de cada push
#   ci/run-local.sh pr               # exatamente o conjunto do PR
#   ci/run-local.sh nightly          # pr + caca a teste intermitente
#   ci/run-local.sh asan valgrind    # jobs avulsos, nessa ordem
#
# Jobs:   static gcc-debug clang-debug gcc-release asan hardened valgrind coverage mqtt flaky
# Nomes antigos do scripts/ci-local.sh continuam aceitos: debug debug-clang release
# sanitizers gates.
#
# Variaveis:
#   CI_IMAGE             nome da imagem (padrao: dauercollect-ci:<hash do ci/image>)
#   CI_SKIP_IMAGE_BUILD  1 = a imagem ja existe (o Actions a constroi com cache proprio)
#   CI_CACHE             1 = ccache e cache do clang-tidy em build/ci-cache (padrao: 1 local,
#                        0 no GitHub Actions e no grupo `nightly`, que sempre parte do zero)
#   FLAKY_REPEAT         repeticoes por teste no job `flaky` (padrao 50)
#   CI_CPUS, CI_MEM_MB, CI_SLOT_MB, CI_SAMPLE_SECONDS: orcamento, ver ci/jobserver.sh
#
# Os jobs pedidos rodam ao mesmo tempo, dentro de um orcamento unico de CPU e RAM que se
# adapta a carga da maquina (ci/jobserver.sh). Com mais de um job, a saida de cada um vai para
# build/ci-out/<job>/job.log, e a tela mostra inicio, fim e o fim do log de quem reprovou.
#
# A arvore de trabalho entra no container por tar, sem build/ nem .git/: o container nunca
# escreve no build/ do host -- so em build/ci-out/<job>, onde ficam os relatorios.

set -euo pipefail

REPOSITORY_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
readonly REPOSITORY_ROOT
readonly NETWORK="dauercollect-ci-net"
readonly BROKER="dauercollect-ci-mosquitto"
readonly BROKER_IMAGE="eclipse-mosquitto:2"
readonly STATE_DIR="${REPOSITORY_ROOT}/build/ci-state"
readonly RUN_DIR="${STATE_DIR}/run"
readonly CACHE_DIR="${REPOSITORY_ROOT}/build/ci-cache"

# shellcheck source=jobserver.sh
source "${REPOSITORY_ROOT}/ci/jobserver.sh"

readonly ALL_JOBS=(static gcc-debug clang-debug gcc-release asan hardened valgrind coverage mqtt flaky)
readonly PR_JOBS=(static gcc-debug clang-debug gcc-release asan hardened valgrind coverage mqtt)
readonly QUICK_JOBS=(static gcc-debug)

log() { printf '\n== %s ==\n' "$*"; }
fail() {
  printf 'FALHOU: %s\n' "$*" >&2
  exit 1
}

# Nome da imagem derivado do conteudo de ci/image: mudar Dockerfile ou pinos gera imagem nova
# sozinho, sem ninguem precisar lembrar de reconstruir.
image_name() {
  if [[ -n "${CI_IMAGE:-}" ]]; then
    printf '%s' "$CI_IMAGE"
    return
  fi
  local digest
  digest=$(cat "${REPOSITORY_ROOT}"/ci/image/* | sha256sum | cut -c1-12)
  printf 'dauercollect-ci:%s' "$digest"
}

IMAGE="$(image_name)"
readonly IMAGE

canonical_job() {
  case "$1" in
    debug) printf 'gcc-debug' ;;
    debug-clang) printf 'clang-debug' ;;
    release) printf 'gcc-release' ;;
    sanitizers) printf 'asan' ;;
    gates) printf 'static' ;;
    *) printf '%s' "$1" ;;
  esac
}

expand_jobs() {
  local argument
  for argument in "$@"; do
    case "$argument" in
      quick) printf '%s\n' "${QUICK_JOBS[@]}" ;;
      pr) printf '%s\n' "${PR_JOBS[@]}" ;;
      nightly) printf '%s\n' "${PR_JOBS[@]}" flaky ;;
      *) canonical_job "$argument" && printf '\n' ;;
    esac
  done
}

ensure_image() {
  if [[ "${CI_SKIP_IMAGE_BUILD:-0}" == "1" ]]; then
    docker image inspect "$IMAGE" >/dev/null 2>&1 || fail "imagem '$IMAGE' nao existe e CI_SKIP_IMAGE_BUILD=1"
    return
  fi
  if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
    log "construindo ${IMAGE} (so quando ci/image muda)"
    docker build --quiet --tag "$IMAGE" "${REPOSITORY_ROOT}/ci/image" >/dev/null
  fi
}

# Executa um comando na imagem, como o usuario do host, sobre uma copia da arvore.
#
# Falha como caso padrao:
# - todo container fica sob dauerci.slice (e o que o orcamento mede) e com teto de memoria:
#   um job descontrolado morre sozinho, em vez de levar o host ao OOM;
# - --oom-score-adj positivo: se faltar memoria no host mesmo assim, o kernel mata a CI antes
#   do editor de quem esta programando;
# - nome previsivel, para a limpeza achar o container se o script for interrompido.
run_in_image() {
  local job="$1" command="$2"
  shift 2
  local out="${REPOSITORY_ROOT}/build/ci-out/${job}"
  rm -rf "$out"
  mkdir -p "$out"

  local memory_mb
  memory_mb=$(jobserver_memory_mb)
  ((memory_mb >= ${CI_SLOT_MB:-512})) || memory_mb=${CI_SLOT_MB:-512}

  local cache_arguments=()
  if [[ "$CI_CACHE" == "1" ]]; then
    mkdir -p "${CACHE_DIR}/ccache" "${CACHE_DIR}/tidy"
    cache_arguments=(--volume "${CACHE_DIR}:/cache" --env CI_CACHE_DIR=/cache)
  fi

  docker run --rm --init "$@" \
    --name "dauerci-${job}-$$" \
    --label dauercollect-ci=1 \
    --cgroup-parent "$JOBSERVER_SLICE" \
    --memory "${memory_mb}m" --memory-swap "${memory_mb}m" \
    --oom-score-adj 500 \
    --user "$(id -u):$(id -g)" \
    --env HOME=/tmp \
    --env CI_OUT=/out \
    --env FLAKY_REPEAT="${FLAKY_REPEAT:-50}" \
    --env CI_JOBSERVER=/jobserver \
    --env MAKEFLAGS="-j --jobserver-auth=fifo:/jobserver" \
    --volume "${RUN_DIR}/jobserver.fifo:/jobserver" \
    "${cache_arguments[@]}" \
    --volume "${REPOSITORY_ROOT}:/repo:ro" \
    --volume "${out}:/out" \
    "$IMAGE" \
    bash -c "
      set -euo pipefail
      # Criado aqui, e nao por --workdir: o docker cria o --workdir como root, antes de
      # trocar para o usuario do host, e a copia da arvore reprovaria por permissao.
      mkdir -p /tmp/work
      cd /tmp/work
      tar -C /repo --exclude=./build --exclude=./.git -cf - . | tar -xf -
      ${command}
    "
}

stop_broker() {
  docker rm -f "$BROKER" >/dev/null 2>&1 || true
  docker network rm "$NETWORK" >/dev/null 2>&1 || true
}

# Broker numa rede propria do docker, e nao na porta 1883 do host: ela costuma estar ocupada
# na maquina de quem desenvolve (mosquitto local, bancada do vcan-demo.sh).
job_mqtt() {
  stop_broker
  docker network create "$NETWORK" >/dev/null
  # EXIT, e nao RETURN: `fail` sai por `exit`, que nao dispara RETURN, e um job reprovado
  # deixaria broker e rede rodando.
  trap stop_broker EXIT
  docker run -d --rm --name "$BROKER" --network "$NETWORK" --label dauercollect-ci=1 "$BROKER_IMAGE" \
    sh -c "printf 'listener 1883\nallow_anonymous true\n' > /m.conf; exec mosquitto -c /m.conf" \
    >/dev/null
  run_in_image mqtt "BROKER_HOST=${BROKER} ci/jobs/mqtt.sh" --network "$NETWORK" ||
    fail "mqtt"
  stop_broker
  trap - EXIT
}

run_job() {
  local job="$1"
  case "$job" in
    static) run_in_image static "ci/jobs/static.sh" || fail static ;;
    gcc-debug) run_in_image "$job" "ci/jobs/workflow.sh debug" || fail "$job" ;;
    clang-debug) run_in_image "$job" "ci/jobs/workflow.sh debug-clang" || fail "$job" ;;
    gcc-release) run_in_image "$job" "ci/jobs/workflow.sh release" || fail "$job" ;;
    asan) run_in_image "$job" "ci/jobs/workflow.sh debug-asan" || fail "$job" ;;
    hardened) run_in_image "$job" "ci/jobs/workflow.sh debug-hardened" || fail "$job" ;;
    valgrind) run_in_image "$job" "ci/jobs/workflow.sh debug-valgrind" || fail "$job" ;;
    coverage) run_in_image coverage "ci/jobs/coverage.sh" || fail coverage ;;
    flaky) run_in_image flaky "ci/jobs/flaky.sh" || fail flaky ;;
    mqtt) job_mqtt ;;
    *) fail "job desconhecido: ${job} (jobs: ${ALL_JOBS[*]})" ;;
  esac
}

elapsed() { printf '%4ss' $((SECONDS - RUN_STARTED)); }

budget_line() {
  local slots pool memory
  read -r slots pool memory <"${RUN_DIR}/budget" 2>/dev/null || return 0
  printf 'orcamento %s/%s CPUs, %s MiB' "$slots" "$(jobserver_cpus)" "$memory"
}

oom_kills() {
  awk '$1 == "oom_kill" { print $2 }' "${JOBSERVER_SLICE_DIR}/memory.events" 2>/dev/null || printf '0'
}

# Ordem de inicio: o job que mais demorou da ultima vez primeiro (LPT). Com tudo rodando ao
# mesmo tempo, o tempo total e o do job mais longo; comecar por ele encurta a cauda. Duracoes
# com e sem cache ficam separadas: com cache um job leva segundos, sem cache, minutos.
durations_file() { printf '%s/durations-cache%s' "$STATE_DIR" "$CI_CACHE"; }

last_duration() { awk -v j="$1" '$1 == j { print $2 }' "$(durations_file)" 2>/dev/null || true; }

order_by_duration() {
  local job
  for job in "$@"; do
    printf '%s %s\n' "$(last_duration "$job")" "$job"
  done | sort -s -k1,1nr | awk '{ print $NF }'
}

record_duration() {
  local job="$1" seconds="$2" file
  file=$(durations_file)
  { grep -v "^${job} " "$file" 2>/dev/null || true; printf '%s %s\n' "$job" "$seconds"; } >"${file}.tmp"
  mv -f "${file}.tmp" "$file"
}

cleanup() {
  local status=$?
  trap - EXIT INT TERM
  local pid
  for pid in "${!RUNNING[@]}"; do kill "$pid" 2>/dev/null || true; done
  # Interrompido no meio: os containers deste run nao podem ficar rodando sozinhos.
  local stale=()
  mapfile -t stale < <(docker ps -aq --filter "name=dauerci-.*-$$\$" 2>/dev/null || true)
  ((${#stale[@]} == 0)) || docker rm -f "${stale[@]}" >/dev/null 2>&1 || true
  stop_broker
  jobserver_stop "$RUN_DIR"
  rm -rf "$RUN_DIR"
  exit "$status"
}

# Cache local sem uso ha 30 dias sai; o ccache cuida do proprio tamanho (CCACHE_MAXSIZE).
prune_cache() {
  [[ -d "${CACHE_DIR}/tidy" ]] || return 0
  find "${CACHE_DIR}/tidy" -type f -mtime +30 -delete 2>/dev/null || true
}

declare -A RUNNING=()

main() {
  [[ $# -gt 0 ]] || set -- pr

  local jobs=() job
  mapfile -t jobs < <(expand_jobs "$@")

  # Valida tudo antes de construir a imagem: erro de digitacao nao custa o download da
  # toolchain.
  for job in "${jobs[@]}"; do
    [[ " ${ALL_JOBS[*]} " == *" ${job} "* ]] || fail "job desconhecido: ${job} (jobs: ${ALL_JOBS[*]})"
  done

  # Cache: ligado na maquina de quem desenvolve; desligado no Actions e no `nightly`, que
  # provam o build a partir do zero.
  local default_cache=1
  [[ "${GITHUB_ACTIONS:-}" == "true" ]] && default_cache=0
  [[ " $* " == *" nightly "* ]] && default_cache=0
  CI_CACHE="${CI_CACHE:-$default_cache}"

  command -v docker >/dev/null 2>&1 || fail "docker nao encontrado no PATH"
  docker info >/dev/null 2>&1 || fail "docker nao respondeu; o servico esta no ar e seu usuario esta no grupo 'docker'?"

  # Uma execucao por vez: duas dividiriam o mesmo broker e somariam dois orcamentos.
  mkdir -p "$STATE_DIR"
  exec {lock_fd}>"${STATE_DIR}/lock"
  if ! flock -n "$lock_fd"; then
    log "outra execucao de ci/run-local.sh em andamento; aguardando ela terminar"
    flock "$lock_fd"
  fi

  ensure_image
  prune_cache

  rm -rf "$RUN_DIR"
  mkdir -p "$RUN_DIR"
  trap cleanup EXIT
  trap 'exit 130' INT TERM
  RUN_STARTED=$SECONDS
  jobserver_start "${RUN_DIR}/jobserver.fifo" "$RUN_DIR"
  log "imagem ${IMAGE}; $(budget_line); cache $([[ $CI_CACHE == 1 ]] && printf ligado || printf desligado)"

  local oom_before
  oom_before=$(oom_kills)

  # Um job so: saida ao vivo na tela (e o caso do GitHub Actions, um job por runner).
  if ((${#jobs[@]} == 1)); then
    read -r -N 1 -u "$JOBSERVER_FD" _
    log "job ${jobs[0]}"
    run_job "${jobs[0]}"
    printf '+' >&"$JOBSERVER_FD"
    log "todos os jobs passaram: ${jobs[*]} ($(elapsed))"
    return 0
  fi

  local pending=() failed=() pid status idle=0 admit_after=0
  mapfile -t pending < <(order_by_duration "${jobs[@]}")
  declare -A started_at=()

  while ((${#pending[@]} > 0 || ${#RUNNING[@]} > 0)); do
    # Recolhe quem terminou.
    for pid in "${!RUNNING[@]}"; do
      kill -0 "$pid" 2>/dev/null && continue
      job="${RUNNING[$pid]}"
      status=0
      wait "$pid" || status=$?
      unset "RUNNING[$pid]"
      printf '+' >&"$JOBSERVER_FD"
      local took=$((SECONDS - started_at[$job]))
      if ((status == 0)); then
        printf '[%s] ok      %-12s %4ss\n' "$(elapsed)" "$job" "$took"
        record_duration "$job" "$took"
      else
        failed+=("$job")
        printf '[%s] FALHOU  %-12s %4ss  log: build/ci-out/%s/job.log\n' "$(elapsed)" "$job" "$took" "$job"
        tail -n 40 "${REPOSITORY_ROOT}/build/ci-out/${job}.log" 2>/dev/null | sed 's/^/    | /'
      fi
    done

    if ((${#pending[@]} == 0)); then
      sleep 0.5
      continue
    fi

    # Admissao so com capacidade ociosa: depois de iniciar um job longo, espera
    # CI_ADMIT_SECONDS para o ninja dele pegar os tokens que quiser, e so entao oferece o que
    # sobrou ao proximo. Sem isso, os nove jobs pegam um token cada no mesmo instante e o job mais
    # longo (o clang-tidy do `static`, ~380 CPU-s) fica com as sobras e vira a cauda: medido,
    # 118 s contra 107 s em sequencia.
    if (($(now_usec) < admit_after)); then
      sleep 0.2
      continue
    fi

    # Um token por job iniciado: e o slot implicito do ninja daquele job.
    if read -r -N 1 -t 0.5 -u "$JOBSERVER_FD" _; then
      idle=0
      job="${pending[0]}"
      pending=("${pending[@]:1}")
      started_at[$job]=$SECONDS
      # O log fica fora de build/ci-out/<job>, que o proprio job apaga e recria ao iniciar;
      # e copiado para la no fim.
      ( run_job "$job" >"${REPOSITORY_ROOT}/build/ci-out/${job}.log" 2>&1
        status=$?
        cp "${REPOSITORY_ROOT}/build/ci-out/${job}.log" "${REPOSITORY_ROOT}/build/ci-out/${job}/job.log" 2>/dev/null || true
        exit "$status" ) &
      RUNNING[$!]="$job"
      # Espera longa so atras de job longo (>= 20 s na ultima vez, ou nunca medido): e ele que
      # precisa encher a maquina. Atras de job curto -- o caso comum com cache quente --, 2 s
      # por job somariam mais que os proprios jobs.
      local last
      last=$(last_duration "$job")
      if [[ -z "$last" ]] || ((last >= 20)); then
        admit_after=$(($(now_usec) + ${CI_ADMIT_SECONDS:-2} * 1000000))
      else
        admit_after=$(($(now_usec) + 300000))
      fi
      printf '[%s] inicio  %-12s %s\n' "$(elapsed)" "$job" "$(budget_line)"
    elif ((${#RUNNING[@]} == 0)); then
      # Nada rodando e nenhum token: tokens se perderam com algum processo morto por SIGKILL.
      # Com nada em uso, o monitor pode recriar o pool inteiro sem duplicar ninguem.
      idle=$((idle + 1))
      if ((idle >= 4)); then
        log "tokens do jobserver perdidos (processo morto?); recriando o pool"
        touch "${RUN_DIR}/reset"
        idle=0
      fi
    fi
  done

  local oom_after
  oom_after=$(oom_kills)
  if ((oom_after > oom_before)); then
    printf 'ATENCAO: %s processo(s) da CI morto(s) por falta de memoria (OOM) nesta execucao.\n' \
      $((oom_after - oom_before)) >&2
  fi

  if ((${#failed[@]} > 0)); then
    fail "jobs reprovados: ${failed[*]} ($(elapsed)); logs em build/ci-out/<job>/job.log"
  fi
  log "todos os jobs passaram: ${jobs[*]} ($(elapsed))"
}

main "$@"
