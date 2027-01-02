#!/usr/bin/env bash
# Flaky test hunt (nightly): repeats every test until failure in random order.
#
# A flaky test is a bug-priority defect. This job exists to surface flakes here in a
# dedicated run instead of normalizing "just re-run" on PRs.
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

readonly REPEAT="${FLAKY_REPEAT:-50}"

for preset in debug debug-asan; do
  ci_log "preset ${preset}: ${REPEAT} repetitions per test, random order"
  cmake --preset "$preset" >/dev/null
  cmake --build --preset "$preset"
  ci_ctest "$preset" --repeat "until-fail:${REPEAT}" --schedule-random \
    --output-junit "$(realpath "$CI_OUT")/junit-flaky-${preset}.xml"
done
