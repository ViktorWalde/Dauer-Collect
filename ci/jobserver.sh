#!/usr/bin/env bash
# Local CI CPU and RAM budget and the jobserver enforcing it. Sourced by ci/run-local.sh;
# runs on the host (or runner), never inside the container image.
#
# CPU -- owner's rule (2026-12-10): CI uses at least 80% of logical CPUs plus whatever else
# is idle. With other programs using 10% of the machine, CI uses 90%:
#
#   slots_cpu = max(ceil(0.8 * N), N - busy_by_others), clamped to [1, N]
#
# "busy_by_others" is host busy CPU (/proc/stat) minus CI containers (all running under
# dauerci.slice), smoothed across samples. Re-evaluated every CI_SAMPLE_SECONDS throughout
# the run: as the rest of the host goes idle, CI scales up; as it gets busy, CI backs off
# down to the 80% floor, never below.
#
# RAM -- this class of host has no swap: running out of memory means OOM, not slowdown. CI
# counts available memory minus a reserve for the rest of the system, and each slot costs
# CI_SLOT_MB (default 512; the largest measured process, clang-tidy, peaks at ~350 MB):
#
#   slots_ram = (available + used_by_ci - reserve) / CI_SLOT_MB
#   reserve   = max(2 GiB, 10% of RAM)
#
# Effective budget is min(slots_cpu, slots_ram). Memory overrides CPU: a slower build is
# better than an OOM killing the developer's editor.
#
# Jobserver: GNU make FIFO protocol mounted into every container. Each token represents one
# heavy process (compiler, clang-tidy, test). The scheduler acquires one token to launch a
# job -- that is the implicit slot for that job's ninja -- while ninja 1.13 in the image and
# ctest in ci/lib.sh acquire the rest. Total heavy processes = live tokens = budget.
#
# Environment variables:
#   CI_CPUS            fixed CPU slots (disables host-load adaptation)
#   CI_MEM_MB          fixed RAM budget for CI in MiB (disables MemAvailable reading)
#   CI_SLOT_MB         memory accounted per slot in MiB (default 512)
#   CI_SAMPLE_SECONDS  re-evaluation interval in seconds (default 2)

readonly JOBSERVER_SLICE="dauerci.slice"
readonly JOBSERVER_SLICE_DIR="/sys/fs/cgroup/${JOBSERVER_SLICE}"

jobserver_cpus() { nproc; }

# Rule floor: ceil(0.8 * N).
jobserver_cpu_floor() {
  local cpus
  cpus=$(jobserver_cpus)
  printf '%s' $(((cpus * 8 + 9) / 10))
}

meminfo_kib() { awk -v key="$1:" '$1 == key { print $2 }' /proc/meminfo; }

# Reserve for the rest of the system, in MiB.
jobserver_reserve_mb() {
  local total_mb=$(($(meminfo_kib MemTotal) / 1024))
  local tenth=$((total_mb / 10))
  printf '%s' $((tenth > 2048 ? tenth : 2048))
}

# Memory currently used by CI, in MiB (0 if the slice does not exist yet).
ci_memory_mb() {
  local current=0
  [[ -r "${JOBSERVER_SLICE_DIR}/memory.current" ]] && current=$(<"${JOBSERVER_SLICE_DIR}/memory.current")
  printf '%s' $((current / 1048576))
}

# Total memory CI is allowed to use, in MiB.
jobserver_memory_mb() {
  if [[ -n "${CI_MEM_MB:-}" ]]; then
    printf '%s' "$CI_MEM_MB"
    return
  fi
  local available_mb=$(($(meminfo_kib MemAvailable) / 1024))
  local budget=$((available_mb + $(ci_memory_mb) - $(jobserver_reserve_mb)))
  printf '%s' $((budget > 0 ? budget : 0))
}

# Single sample: "<host busy jiffies> <host total jiffies> <CI CPU usec>".
cpu_sample() {
  local _label user nice system idle iowait irq softirq steal _rest ci_usec=0
  read -r _label user nice system idle iowait irq softirq steal _rest </proc/stat
  if [[ -r "${JOBSERVER_SLICE_DIR}/cpu.stat" ]]; then
    ci_usec=$(awk '$1 == "usage_usec" { print $2 }' "${JOBSERVER_SLICE_DIR}/cpu.stat")
  fi
  local busy=$((user + nice + system + irq + softirq + steal))
  printf '%s %s %s\n' "$busy" "$((busy + idle + iowait))" "$ci_usec"
}

# Target slots from two samples and the previous moving average of "busy by others"
# (milli-CPUs). Prints "<slots> <new average>".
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
  # Milli-CPUs: host and CI utilization during the interval.
  local host_milli=$(((busy1 - busy0) * cpus * 1000 / total_delta))
  local ci_milli=$(((ci1 - ci0) * 1000 / (elapsed_usec > 0 ? elapsed_usec : 1)))
  local others=$((host_milli - ci_milli))
  ((others > 0)) || others=0
  # Equal-weight moving average of history and current sample: absorbs isolated spikes
  # without lagging behind sustained load changes.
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

# Keeps the live token count equal to the target. Runs in the background until $state/stop
# appears. Only this monitor creates or destroys tokens; the scheduler and jobs only acquire
# and return them.
#
# Lost tokens (a process killed by SIGKILL while holding one) do not return on their own.
# When the scheduler detects this -- no jobs running yet the FIFO is empty -- it creates
# $state/reset; with nothing in flight, the monitor zeroes the count and rebuilds the pool.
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
    # Drain only tokens currently idle in the FIFO; in-use tokens will return and be trimmed later.
    while ((pool > target)) && read -r -N 1 -t 0.01 -u "$fd" _; do
      pool=$((pool - 1))
    done
    printf '%s %s %s\n' "$target" "$pool" "$(jobserver_memory_mb)" >"${state}/budget.tmp"
    mv -f "${state}/budget.tmp" "${state}/budget"
  done
  exec {fd}>&-
}

# Creates the FIFO with the initial pool and starts the monitor. Sets JOBSERVER_FD
# (scheduler descriptor to acquire and return tokens) and JOBSERVER_MONITOR (monitor PID).
#
# The descriptor stays open for the entire run: a FIFO with no open descriptor discards its
# buffered bytes, which would drop tokens between seeding and the monitor opening it.
jobserver_start() {
  local fifo="$1" state="$2"
  local before after start target average count
  mkfifo "$fifo"
  exec {JOBSERVER_FD}<>"$fifo"

  # Initial measurement before launching any job so the pool starts at the right size.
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
  # Do not wait for the monitor's `sleep` to finish: tokens no longer matter at shutdown.
  kill "$JOBSERVER_MONITOR" 2>/dev/null || true
  wait "$JOBSERVER_MONITOR" 2>/dev/null || true
  JOBSERVER_MONITOR=""
}
