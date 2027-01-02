#!/usr/bin/env bash
#
# Runs CI jobs inside the pinned image (ci/image). This is the single entry point on both
# developer hosts and GitHub Actions: workflows only build the image and call this script,
# eliminating "works locally, fails in CI" caused by toolchain or step drift.
#
# Usage:
#   ci/run-local.sh quick            # static + gcc-debug: before every push
#   ci/run-local.sh pr               # exact PR job set
#   ci/run-local.sh nightly          # pr + flaky test hunt
#   ci/run-local.sh asan valgrind    # individual jobs, in order
#
# Jobs:   static gcc-debug clang-debug gcc-release asan hardened valgrind coverage mqtt flaky package
# Legacy names from scripts/ci-local.sh remain accepted: debug debug-clang release
# sanitizers gates.
#
# Environment variables:
#   CI_IMAGE             image name (default: dauercollect-ci:<hash of ci/image>)
#   CI_SKIP_IMAGE_BUILD  1 = image already exists (Actions builds it with its own cache)
#   CI_CACHE             1 = ccache and clang-tidy cache in build/ci-cache (default: 1 local,
#                        0 on GitHub Actions and in `nightly`, which always build from scratch)
#   FLAKY_REPEAT         repetitions per test in the `flaky` job (default 50)
#   CI_CPUS, CI_MEM_MB, CI_SLOT_MB, CI_SAMPLE_SECONDS: resource budget, see ci/jobserver.sh
#
# Requested jobs run concurrently within a single CPU and RAM budget that adapts to host
# load (ci/jobserver.sh). When running multiple jobs, each job's output goes to
# build/ci-out/<job>/job.log, and the terminal shows start, finish, and the tail of any
# failing job's log.
#
# The working tree enters the container via tar, excluding build/ and .git/: the container
# never writes to the host's build/ -- only to build/ci-out/<job> where reports live.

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

readonly ALL_JOBS=(static gcc-debug clang-debug gcc-release asan hardened valgrind coverage mqtt flaky package)
readonly PR_JOBS=(static gcc-debug clang-debug gcc-release asan hardened valgrind coverage mqtt)
readonly QUICK_JOBS=(static gcc-debug)

log() { printf '\n== %s ==\n' "$*"; }
fail() {
  printf 'FAILED: %s\n' "$*" >&2
  exit 1
}

# Image tag derived from ci/image contents: editing Dockerfile or pins automatically triggers
# a new image without requiring anyone to remember to rebuild.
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
    docker image inspect "$IMAGE" >/dev/null 2>&1 || fail "image '$IMAGE' does not exist and CI_SKIP_IMAGE_BUILD=1"
    return
  fi
  if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
    log "building ${IMAGE} (only when ci/image changes)"
    docker build --quiet --tag "$IMAGE" "${REPOSITORY_ROOT}/ci/image" >/dev/null
  fi
}

# Run a command inside the image as the host user over a copy of the working tree.
#
# Failure-safe defaults:
# - every container runs under dauerci.slice (what the budget measures) with a memory cap,
#   so a runaway job dies on its own instead of driving the host into OOM;
# - positive --oom-score-adj: if the host still runs low on memory, the kernel kills CI
#   before the developer's editor;
# - predictable container name so cleanup can remove it if the script is interrupted.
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

  local release_arguments=()
  [[ -n "${RELEASE_VERSION:-}" ]] && release_arguments+=(--env "RELEASE_VERSION=${RELEASE_VERSION}")
  [[ -n "${RELEASE_COMMIT:-}" ]] && release_arguments+=(--env "RELEASE_COMMIT=${RELEASE_COMMIT}")
  [[ -n "${SOURCE_DATE_EPOCH:-}" ]] && release_arguments+=(--env "SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH}")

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
    "${release_arguments[@]}" \
    --volume "${REPOSITORY_ROOT}:/repo:ro" \
    --volume "${out}:/out" \
    "$IMAGE" \
    bash -c "
      set -euo pipefail
      # Created here rather than via --workdir: Docker creates --workdir as root before
      # switching to the host user, causing the tree copy to fail with permission denied.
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

# Run the broker on a dedicated Docker network rather than host port 1883, which is often
# already in use on developer machines (local mosquitto or vcan-demo.sh bench).
job_mqtt() {
  stop_broker
  docker network create "$NETWORK" >/dev/null
  # EXIT rather than RETURN: `fail` exits via `exit`, which does not fire RETURN, so a
  # failing job would leave the broker and network behind.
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
    package) run_in_image package "ci/jobs/package.sh" || fail package ;;
    mqtt) job_mqtt ;;
    *) fail "unknown job: ${job} (jobs: ${ALL_JOBS[*]})" ;;
  esac
}

elapsed() { printf '%4ss' $((SECONDS - RUN_STARTED)); }

budget_line() {
  local slots pool memory
  read -r slots pool memory <"${RUN_DIR}/budget" 2>/dev/null || return 0
  printf 'budget %s/%s CPUs, %s MiB' "$slots" "$(jobserver_cpus)" "$memory"
}

oom_kills() {
  awk '$1 == "oom_kill" { print $2 }' "${JOBSERVER_SLICE_DIR}/memory.events" 2>/dev/null || printf '0'
}

# Launch order: longest job from the previous run first (LPT). With concurrent execution,
# total wall time is bounded by the longest job; starting it first shortens the tail.
# Durations with and without cache are tracked separately: cached jobs take seconds, cold
# ones take minutes.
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
  # Interrupted mid-run: containers from this invocation must not be left orphaned.
  local stale=()
  mapfile -t stale < <(docker ps -aq --filter "name=dauerci-.*-$$\$" 2>/dev/null || true)
  ((${#stale[@]} == 0)) || docker rm -f "${stale[@]}" >/dev/null 2>&1 || true
  stop_broker
  jobserver_stop "$RUN_DIR"
  rm -rf "$RUN_DIR"
  exit "$status"
}

# Prune local tidy cache entries unused for 30 days; ccache manages its own size (CCACHE_MAXSIZE).
prune_cache() {
  [[ -d "${CACHE_DIR}/tidy" ]] || return 0
  find "${CACHE_DIR}/tidy" -type f -mtime +30 -delete 2>/dev/null || true
}

declare -A RUNNING=()

main() {
  [[ $# -gt 0 ]] || set -- pr

  local jobs=() job
  mapfile -t jobs < <(expand_jobs "$@")

  # Validate all job names before building the image so a typo never triggers a toolchain
  # download.
  for job in "${jobs[@]}"; do
    [[ " ${ALL_JOBS[*]} " == *" ${job} "* ]] || fail "unknown job: ${job} (jobs: ${ALL_JOBS[*]})"
  done

  # Cache: enabled on developer machines; disabled on GitHub Actions and `nightly`, which
  # verify clean builds from scratch.
  local default_cache=1
  [[ "${GITHUB_ACTIONS:-}" == "true" ]] && default_cache=0
  [[ " $* " == *" nightly "* ]] && default_cache=0
  CI_CACHE="${CI_CACHE:-$default_cache}"

  command -v docker >/dev/null 2>&1 || fail "docker not found in PATH"
  docker info >/dev/null 2>&1 || fail "docker did not respond; is the daemon running and is your user in the 'docker' group?"

  # One run at a time: two concurrent runs would share the same broker and double the budget.
  mkdir -p "$STATE_DIR"
  exec {lock_fd}>"${STATE_DIR}/lock"
  if ! flock -n "$lock_fd"; then
    log "another ci/run-local.sh run is in progress; waiting for it to finish"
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
  log "image ${IMAGE}; $(budget_line); cache $([[ $CI_CACHE == 1 ]] && printf on || printf off)"

  local oom_before
  oom_before=$(oom_kills)

  # Single job: stream output live to the terminal (this is also the GitHub Actions case,
  # one job per runner).
  if ((${#jobs[@]} == 1)); then
    read -r -N 1 -u "$JOBSERVER_FD" _
    log "job ${jobs[0]}"
    run_job "${jobs[0]}"
    printf '+' >&"$JOBSERVER_FD"
    log "all jobs passed: ${jobs[*]} ($(elapsed))"
    return 0
  fi

  local pending=() failed=() pid status idle=0 admit_after=0
  mapfile -t pending < <(order_by_duration "${jobs[@]}")
  declare -A started_at=()

  while ((${#pending[@]} > 0 || ${#RUNNING[@]} > 0)); do
    # Reap completed jobs.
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
        printf '[%s] FAILED  %-12s %4ss  log: build/ci-out/%s/job.log\n' "$(elapsed)" "$job" "$took" "$job"
        tail -n 40 "${REPOSITORY_ROOT}/build/ci-out/${job}.log" 2>/dev/null | sed 's/^/    | /'
      fi
    done

    if ((${#pending[@]} == 0)); then
      sleep 0.5
      continue
    fi

    # Admit new jobs only when capacity is idle: after launching a long job, wait
    # CI_ADMIT_SECONDS so its ninja can grab the tokens it needs before offering leftovers
    # to the next job. Without this, all nine jobs grab one token simultaneously and the
    # longest job (`static` clang-tidy, ~380 CPU-s) gets starved into the tail: measured
    # 118 s vs 107 s sequentially.
    if (($(now_usec) < admit_after)); then
      sleep 0.2
      continue
    fi

    # One token per launched job: this is the implicit slot for that job's ninja.
    if read -r -N 1 -t 0.5 -u "$JOBSERVER_FD" _; then
      idle=0
      job="${pending[0]}"
      pending=("${pending[@]:1}")
      started_at[$job]=$SECONDS
      # Store the log outside build/ci-out/<job>, which the job itself wipes and recreates on
      # startup, then copy it inside at the end.
      ( run_job "$job" >"${REPOSITORY_ROOT}/build/ci-out/${job}.log" 2>&1
        status=$?
        cp "${REPOSITORY_ROOT}/build/ci-out/${job}.log" "${REPOSITORY_ROOT}/build/ci-out/${job}/job.log" 2>/dev/null || true
        exit "$status" ) &
      RUNNING[$!]="$job"
      # Apply the longer admission delay only after a long job (>= 20 s last time, or never
      # measured): that is the one that needs to saturate the machine. After a short job --
      # the common warm-cache case -- 2 s per job would add up to more than the jobs themselves.
      local last
      last=$(last_duration "$job")
      if [[ -z "$last" ]] || ((last >= 20)); then
        admit_after=$(($(now_usec) + ${CI_ADMIT_SECONDS:-2} * 1000000))
      else
        admit_after=$(($(now_usec) + 300000))
      fi
      printf '[%s] start   %-12s %s\n' "$(elapsed)" "$job" "$(budget_line)"
    elif ((${#RUNNING[@]} == 0)); then
      # Nothing running and no tokens left: tokens were lost when a process was SIGKILLed.
      # With nothing in flight, the monitor can safely rebuild the entire pool.
      idle=$((idle + 1))
      if ((idle >= 4)); then
        log "jobserver tokens lost (killed process?); recreating pool"
        touch "${RUN_DIR}/reset"
        idle=0
      fi
    fi
  done

  local oom_after
  oom_after=$(oom_kills)
  if ((oom_after > oom_before)); then
    printf 'WARNING: %s CI process(es) killed by out-of-memory (OOM) during this run.\n' \
      $((oom_after - oom_before)) >&2
  fi

  if ((${#failed[@]} > 0)); then
    fail "failed jobs: ${failed[*]} ($(elapsed)); logs in build/ci-out/<job>/job.log"
  fi
  log "all jobs passed: ${jobs[*]} ($(elapsed))"
}

main "$@"
