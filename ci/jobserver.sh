#!/usr/bin/env bash
# Orcamento de CPU e de RAM da CI local e o jobserver que o aplica. Lido com `source` por
# ci/run-local.sh; roda no host (ou no runner), nunca dentro da imagem.
#
# CPU -- regra do dono (2026-12-10): a CI usa no minimo 80% dos CPUs logicos e, alem disso,
# tudo o que estiver livre. Com outros programas ocupando 10% da maquina, ela usa 90%:
#
#   slots_cpu = max(ceil(0,8 * N), N - ocupado_por_outros), dentro de [1, N]
#
# "Ocupado por outros" e a CPU ocupada no host (/proc/stat) menos a dos containers da CI (que
# rodam todos sob o slice dauerci.slice), suavizado entre amostras. E reavaliado a cada
# CI_SAMPLE_SECONDS durante toda a execucao: se o resto da maquina esvazia, a CI cresce; se
# enche, a CI recua ate o piso de 80%, nunca abaixo.
#
# RAM -- nesta classe de maquina nao ha swap: faltar memoria e OOM, nao lentidao. A CI conta
# com a memoria disponivel menos uma reserva para o resto do sistema, e cada slot vale
# CI_SLOT_MB (padrao 512; o maior processo medido, um clang-tidy, chega a 350 MB):
#
#   slots_ram = (disponivel + usado_pela_ci - reserva) / CI_SLOT_MB
#   reserva   = max(2 GiB, 10% da RAM)
#
# O orcamento efetivo e min(slots_cpu, slots_ram). Memoria vence CPU: e melhor um build mais
# lento que um OOM derrubando o editor de quem esta programando.
#
# Jobserver: protocolo do GNU make sobre um fifo, montado em todo container. Cada token e um
# processo pesado (compilador, clang-tidy, teste). O escalonador pega um token para iniciar um
# job -- e o slot implicito do ninja daquele job --; o ninja 1.13 da imagem e o ctest de
# ci/lib.sh pegam os demais. Total de processos pesados = tokens existentes = orcamento.
#
# Variaveis:
#   CI_CPUS            slots fixos de CPU (desliga a adaptacao a carga do host)
#   CI_MEM_MB          memoria fixa para a CI, em MiB (desliga a leitura de MemAvailable)
#   CI_SLOT_MB         memoria contada por slot, em MiB (padrao 512)
#   CI_SAMPLE_SECONDS  intervalo de reavaliacao (padrao 2)

readonly JOBSERVER_SLICE="dauerci.slice"
readonly JOBSERVER_SLICE_DIR="/sys/fs/cgroup/${JOBSERVER_SLICE}"

jobserver_cpus() { nproc; }

# Piso da regra: ceil(0,8 * N).
jobserver_cpu_floor() {
  local cpus
  cpus=$(jobserver_cpus)
  printf '%s' $(((cpus * 8 + 9) / 10))
}

meminfo_kib() { awk -v key="$1:" '$1 == key { print $2 }' /proc/meminfo; }

# Reserva para o resto do sistema, em MiB.
jobserver_reserve_mb() {
  local total_mb=$(($(meminfo_kib MemTotal) / 1024))
  local tenth=$((total_mb / 10))
  printf '%s' $((tenth > 2048 ? tenth : 2048))
}

# Memoria que a CI esta usando agora, em MiB (0 se o slice ainda nao existe).
ci_memory_mb() {
  local current=0
  [[ -r "${JOBSERVER_SLICE_DIR}/memory.current" ]] && current=$(<"${JOBSERVER_SLICE_DIR}/memory.current")
  printf '%s' $((current / 1048576))
}

# Memoria que a CI pode ocupar no total, em MiB.
jobserver_memory_mb() {
  if [[ -n "${CI_MEM_MB:-}" ]]; then
    printf '%s' "$CI_MEM_MB"
    return
  fi
  local available_mb=$(($(meminfo_kib MemAvailable) / 1024))
  local budget=$((available_mb + $(ci_memory_mb) - $(jobserver_reserve_mb)))
  printf '%s' $((budget > 0 ? budget : 0))
}

# Uma amostra: "<jiffies ocupados do host> <jiffies totais> <usec de CPU da CI>".
cpu_sample() {
  local _label user nice system idle iowait irq softirq steal _rest ci_usec=0
  read -r _label user nice system idle iowait irq softirq steal _rest </proc/stat
  if [[ -r "${JOBSERVER_SLICE_DIR}/cpu.stat" ]]; then
    ci_usec=$(awk '$1 == "usage_usec" { print $2 }' "${JOBSERVER_SLICE_DIR}/cpu.stat")
  fi
  local busy=$((user + nice + system + irq + softirq + steal))
  printf '%s %s %s\n' "$busy" "$((busy + idle + iowait))" "$ci_usec"
}

# Slots alvo a partir de duas amostras e da media anterior de "ocupado por outros"
# (milesimos de CPU). Imprime "<slots> <nova media>".
jobserver_target() {
  local before="$1" after="$2" others_average="$3" elapsed_usec="$4"
  local cpus floor
  cpus=$(jobserver_cpus)
  floor=$(jobserver_cpu_floor)

  local busy0 total0 ci0 busy1 total1 ci1
  read -r busy0 total0 ci0 <<<"$before"
  read -r busy1 total1 ci1 <<<"$after"

  local total_delta=$((total1 - total0))
  ((total_delta > 0)) || total_delta=1
  # Milesimos de CPU: ocupacao do host e da CI no intervalo.
  local host_milli=$(((busy1 - busy0) * cpus * 1000 / total_delta))
  local ci_milli=$(((ci1 - ci0) * 1000 / (elapsed_usec > 0 ? elapsed_usec : 1)))
  local others=$((host_milli - ci_milli))
  ((others > 0)) || others=0
  # Media com peso igual para o passado e a amostra: absorve um pico isolado sem demorar a
  # reagir a uma mudanca que persiste.
  local average=$(((others_average + others) / 2))

  local slots
  if [[ -n "${CI_CPUS:-}" ]]; then
    slots="$CI_CPUS"
  else
    slots=$((cpus - (average + 999) / 1000))
    ((slots >= floor)) || slots=$floor
  fi

  local memory_slots=$(($(jobserver_memory_mb) / ${CI_SLOT_MB:-512}))
  ((slots <= memory_slots)) || slots=$memory_slots
  ((slots <= cpus)) || slots=$cpus
  ((slots >= 1)) || slots=1
  printf '%s %s\n' "$slots" "$average"
}

now_usec() {
  local seconds="${EPOCHREALTIME%[.,]*}" fraction="${EPOCHREALTIME#*[.,]}"
  printf '%s' $((seconds * 1000000 + 10#$fraction))
}

# Mantem o numero de tokens existentes igual ao alvo. Roda em segundo plano ate o arquivo
# $state/stop aparecer. So ele cria e destroi tokens; o escalonador e os jobs apenas pegam e
# devolvem.
#
# Token perdido (processo morto por SIGKILL enquanto segurava um) nao volta sozinho. Quando o
# escalonador detecta isso -- nenhum job rodando e mesmo assim fifo vazio --, cria
# $state/reset; com nada em uso, o monitor zera a contagem e recria o pool inteiro.
jobserver_monitor() {
  local fifo="$1" state="$2" pool="$3" average="$4"
  local fd before after before_time after_time target
  exec {fd}<>"$fifo"

  before=$(cpu_sample)
  before_time=$(now_usec)
  while [[ ! -e "${state}/stop" ]]; do
    sleep "${CI_SAMPLE_SECONDS:-2}"

    if [[ -e "${state}/reset" ]]; then
      while read -r -N 1 -t 0.01 -u "$fd" _; do :; done
      pool=0
      rm -f "${state}/reset"
    fi

    after=$(cpu_sample)
    after_time=$(now_usec)
    read -r target average < <(jobserver_target "$before" "$after" "$average" $((after_time - before_time)))
    before="$after"
    before_time="$after_time"

    while ((pool < target)); do
      printf '+' >&"$fd"
      pool=$((pool + 1))
    done
    # Recolher so o que esta parado no fifo; o que esta em uso volta e e recolhido depois.
    while ((pool > target)) && read -r -N 1 -t 0.01 -u "$fd" _; do
      pool=$((pool - 1))
    done
    printf '%s %s %s\n' "$target" "$pool" "$(jobserver_memory_mb)" >"${state}/budget.tmp"
    mv -f "${state}/budget.tmp" "${state}/budget"
  done
  exec {fd}>&-
}

# Cria o fifo com o pool inicial e sobe o monitor. Define JOBSERVER_FD (descritor do
# escalonador para pegar e devolver tokens) e JOBSERVER_MONITOR (PID do monitor).
#
# O descritor fica aberto a execucao inteira: um fifo sem nenhum descritor aberto descarta o
# que tem dentro, e os tokens sumiriam entre a semeadura e a abertura pelo monitor.
jobserver_start() {
  local fifo="$1" state="$2"
  local before after start target average count
  mkfifo "$fifo"
  exec {JOBSERVER_FD}<>"$fifo"

  # Primeira medida antes de iniciar qualquer job: o pool ja nasce do tamanho certo.
  before=$(cpu_sample)
  start=$(now_usec)
  sleep 0.5
  after=$(cpu_sample)
  read -r target average < <(jobserver_target "$before" "$after" 0 $(($(now_usec) - start)))
  for ((count = 0; count < target; count++)); do printf '+' >&"$JOBSERVER_FD"; done
  printf '%s %s %s\n' "$target" "$target" "$(jobserver_memory_mb)" >"${state}/budget"

  jobserver_monitor "$fifo" "$state" "$target" "$average" &
  JOBSERVER_MONITOR=$!
}

jobserver_stop() {
  local state="$1"
  [[ -n "${JOBSERVER_MONITOR:-}" ]] || return 0
  touch "${state}/stop"
  # Sem esperar o fim do `sleep` do monitor: no fim da execucao os tokens nao importam mais.
  kill "$JOBSERVER_MONITOR" 2>/dev/null || true
  wait "$JOBSERVER_MONITOR" 2>/dev/null || true
  JOBSERVER_MONITOR=""
}
