#!/usr/bin/env bash
# Installs or upgrades DauerCollect from an extracted .tar.gz package or build directory,
# with atomic binary replacement and preservation of local configuration.
#
# Usage:
#   sudo packaging/install.sh [options]
#
# Options:
#   --binary <path>        dauercollect_app binary to install
#   --unit <path>          systemd unit file to install
#   --prefix <dir>         install prefix (default: /usr/local)
#   --unit-dir <dir>       systemd unit directory (default: /etc/systemd/system)
#   --force-unit           overwrite existing systemd unit (saves a .prev backup)
#   --no-systemd           skip systemctl and systemd-analyze commands
#   --dry-run              validate inputs and print actions without modifying the system
#   --help                 show this help message

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
readonly SCRIPT_DIR

PREFIX="/usr/local"
UNIT_DIR="/etc/systemd/system"
BINARY_SOURCE=""
UNIT_SOURCE=""
FORCE_UNIT=0
USE_SYSTEMD=1
DRY_RUN=0
RENDERED_UNIT=""

usage() {
  cat <<'EOF'
Usage: install.sh [options]

Options:
  --binary <path>      path to the dauercollect_app binary
  --unit <path>        path to the dauercollect.service file
  --prefix <dir>       destination prefix (default: /usr/local)
  --unit-dir <dir>     systemd unit directory (default: /etc/systemd/system)
  --force-unit         overwrite existing dauercollect.service (saves .prev)
  --no-systemd         skip systemd validation and reload
  --dry-run            validate and print actions without writing anything
  --help               show this message
EOF
}

fail() {
  printf 'ERROR: %s\n' "$*" >&2
  exit 1
}

run_cmd() {
  if ((DRY_RUN == 1)); then
    printf '[dry-run]'
    printf ' %q' "$@"
    printf '\n'
    return 0
  fi
  "$@"
}

detect_defaults() {
  if [[ -z "$BINARY_SOURCE" ]]; then
    local candidate
    for candidate in \
      "${SCRIPT_DIR}/../../bin/dauercollect_app" \
      "${SCRIPT_DIR}/../build/release/dauercollect_app" \
      "${SCRIPT_DIR}/../build/debug/dauercollect_app"; do
      if [[ -x "$candidate" ]]; then
        BINARY_SOURCE="$candidate"
        break
      fi
    done
  fi

  if [[ -z "$UNIT_SOURCE" ]]; then
    local candidate
    for candidate in \
      "${SCRIPT_DIR}/../../lib/systemd/system/dauercollect.service" \
      "${SCRIPT_DIR}/dauercollect.service"; do
      if [[ -f "$candidate" ]]; then
        UNIT_SOURCE="$candidate"
        break
      fi
    done
  fi
}

parse_args() {
  while (($# > 0)); do
    case "$1" in
      --binary)
        (($# >= 2)) || fail "--binary requires a path"
        BINARY_SOURCE="$2"
        shift 2
        ;;
      --unit)
        (($# >= 2)) || fail "--unit requires a path"
        UNIT_SOURCE="$2"
        shift 2
        ;;
      --prefix)
        (($# >= 2)) || fail "--prefix requires a directory"
        PREFIX="$2"
        shift 2
        ;;
      --unit-dir)
        (($# >= 2)) || fail "--unit-dir requires a directory"
        UNIT_DIR="$2"
        shift 2
        ;;
      --force-unit)
        FORCE_UNIT=1
        shift
        ;;
      --no-systemd)
        USE_SYSTEMD=0
        shift
        ;;
      --dry-run)
        DRY_RUN=1
        shift
        ;;
      --help|-h)
        usage
        exit 0
        ;;
      *)
        fail "unknown option: $1"
        ;;
    esac
  done
}

main() {
  parse_args "$@"
  detect_defaults

  [[ -n "$BINARY_SOURCE" && -f "$BINARY_SOURCE" ]] ||
    fail "dauercollect_app binary not found (use --binary <path>)"
  [[ -x "$BINARY_SOURCE" ]] || fail "binary is not executable: $BINARY_SOURCE"
  [[ -n "$UNIT_SOURCE" && -f "$UNIT_SOURCE" ]] ||
    fail "dauercollect.service unit not found (use --unit <path>)"

  # Basic sanity check before touching destination: the binary must launch and answer --help.
  "$BINARY_SOURCE" --help >/dev/null || fail "binary failed --help check"

  local bin_dir="${PREFIX%/}/bin"
  local bin_dest="${bin_dir}/dauercollect_app"
  local bin_stage="${bin_dest}.new"
  local bin_backup="${bin_dest}.prev"
  local unit_dest="${UNIT_DIR%/}/dauercollect.service"
  RENDERED_UNIT="$(mktemp)"
  trap 'rm -f "${RENDERED_UNIT:-}"' EXIT

  sed "s|^ExecStart=[^ ]*|ExecStart=${bin_dest}|" "$UNIT_SOURCE" >"$RENDERED_UNIT"

  run_cmd install -d -m 0755 "$bin_dir"
  if [[ -f "$bin_dest" ]]; then
    run_cmd cp -f "$bin_dest" "$bin_backup"
  fi
  run_cmd install -m 0755 "$BINARY_SOURCE" "$bin_stage"
  run_cmd mv -f "$bin_stage" "$bin_dest"

  run_cmd install -d -m 0755 "$UNIT_DIR"
  if [[ -f "$unit_dest" && "$FORCE_UNIT" -eq 0 ]]; then
    printf 'Existing unit preserved at %s; new template saved to %s.new\n' \
      "$unit_dest" "$unit_dest"
    run_cmd install -m 0644 "$RENDERED_UNIT" "${unit_dest}.new"
  else
    if [[ -f "$unit_dest" ]]; then
      run_cmd cp -f "$unit_dest" "${unit_dest}.prev"
    fi
    run_cmd install -m 0644 "$RENDERED_UNIT" "$unit_dest"
  fi

  if ((USE_SYSTEMD == 1)) && command -v systemctl >/dev/null 2>&1 && [[ -d /run/systemd/system ]]; then
    if command -v systemd-analyze >/dev/null 2>&1 && ((DRY_RUN == 0)); then
      systemd-analyze verify "$unit_dest" || true
    fi
    run_cmd systemctl daemon-reload
    if systemctl is-active --quiet dauercollect.service; then
      printf 'Restarting dauercollect.service after upgrade...\n'
      run_cmd systemctl restart dauercollect.service
    else
      printf 'Installation complete. Review %s and enable with:\n' "$unit_dest"
      printf '  sudo systemctl enable --now dauercollect.service\n'
    fi
  else
    printf 'Installation complete at %s (unit at %s).\n' "$bin_dest" "$unit_dest"
  fi
}

main "$@"
