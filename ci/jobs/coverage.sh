#!/usr/bin/env bash
# Source-based coverage (llvm-cov) for the library, enforced against ci/coverage-floor.txt.
#
# Counts only src/ and include/: tests covering tests prove nothing. The floor is a ratchet
# that only moves up. When measured coverage exceeds the floor, this job suggests the new
# value; raising the floor happens in a PR so the increase is explicit.
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

readonly BUILD=build/coverage
readonly FLOOR_FILE=ci/coverage-floor.txt

# The llvm-cov version must match the Clang that instrumented the binaries: profile format
# changes across major versions.
clang_major=$(clang++ -dumpversion | cut -d. -f1)
llvm_tool() {
  if command -v "$1-${clang_major}" >/dev/null 2>&1; then printf '%s' "$1-${clang_major}"; else printf '%s' "$1"; fi
}
LLVM_PROFDATA=$(llvm_tool llvm-profdata)
LLVM_COV=$(llvm_tool llvm-cov)

rm -rf "${BUILD}/profiles"
ci_workflow coverage

ci_log "merging coverage profiles"
"$LLVM_PROFDATA" merge -sparse "${BUILD}"/profiles/*.profraw -o "${BUILD}/coverage.profdata"

objects=()
for binary in "${BUILD}"/dauercollect_*_tests; do
  objects+=(-object "$binary")
done

ignore='(^|/)(tests|apps)/'
"$LLVM_COV" report "${objects[@]:1}" -instr-profile="${BUILD}/coverage.profdata" \
  -ignore-filename-regex="$ignore" | tee "${CI_OUT}/coverage-report.txt"
"$LLVM_COV" export "${objects[@]:1}" -instr-profile="${BUILD}/coverage.profdata" \
  -ignore-filename-regex="$ignore" -format=lcov >"${CI_OUT}/lcov.info"
"$LLVM_COV" show "${objects[@]:1}" -instr-profile="${BUILD}/coverage.profdata" \
  -ignore-filename-regex="$ignore" -format=html -output-dir="${CI_OUT}/coverage-html" >/dev/null

totals=$(grep '^TOTAL' "${CI_OUT}/coverage-report.txt")
# TOTAL columns: regions(3), functions(3), lines(3), branches(3); percentage is the third.
line_percent=$(awk '{print $10}' <<<"$totals" | tr -d '%')
branch_percent=$(awk '{print $13}' <<<"$totals" | tr -d '%')

# shellcheck source=/dev/null
source "$FLOOR_FILE"
ci_log "coverage: lines ${line_percent}% (floor ${LINES_FLOOR}%), branches ${branch_percent}% (floor ${BRANCHES_FLOOR}%)"

below() { awk -v a="$1" -v b="$2" 'BEGIN { exit !(a + 0 < b + 0) }'; }
if below "$line_percent" "$LINES_FLOOR" || below "$branch_percent" "$BRANCHES_FLOOR"; then
  ci_fail "coverage below floor in ${FLOOR_FILE}"
fi

# The ratchet steps in whole percentage points: suggesting fractional bumps would add noise
# on every run.
line_whole=${line_percent%.*}
branch_whole=${branch_percent%.*}
if ((line_whole > LINES_FLOOR || branch_whole > BRANCHES_FLOOR)); then
  printf 'coverage above floor: bump %s to LINES_FLOOR=%s BRANCHES_FLOOR=%s\n' \
    "$FLOOR_FILE" "$line_whole" "$branch_whole"
fi
