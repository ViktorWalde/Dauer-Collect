#!/usr/bin/env bash
# Removes the DauerCollect binary and systemd unit without deleting the durable queue in
# /var/lib/dauercollect.
#
# Usage:
#   sudo packaging/uninstall.sh [--prefix /usr/local] [--unit-dir /etc/systemd/system] [--dry-run]

set -euo pipefail

PREFIX="/usr/local"
UNIT_DIR="/etc/systemd/system"
USE_SYSTEMD=1
DRY_RUN=0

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

while (($# > 0)); do
  case "$1" in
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
    --no-systemd)
      USE_SYSTEMD=0
      shift
      ;;
    --dry-run)
      DRY_RUN=1
      shift
      ;;
    --help|-h)
      printf 'Usage: uninstall.sh [--prefix /usr/local] [--unit-dir /etc/systemd/system] [--no-systemd] [--dry-run]\n'
      exit 0
      ;;
    *)
      fail "unknown option: $1"
      ;;
  esac
done

if ((USE_SYSTEMD == 1)) && command -v systemctl >/dev/null 2>&1 && [[ -d /run/systemd/system ]]; then
  if systemctl is-active --quiet dauercollect.service; then
    run_cmd systemctl stop dauercollect.service
  fi
  if systemctl is-enabled --quiet dauercollect.service; then
    run_cmd systemctl disable dauercollect.service
  fi
fi

run_cmd rm -f "${PREFIX%/}/bin/dauercollect_app" "${PREFIX%/}/bin/dauercollect_app.prev"
run_cmd rm -f "${UNIT_DIR%/}/dauercollect.service" "${UNIT_DIR%/}/dauercollect.service.new" "${UNIT_DIR%/}/dauercollect.service.prev"

if ((USE_SYSTEMD == 1)) && command -v systemctl >/dev/null 2>&1 && [[ -d /run/systemd/system ]]; then
  run_cmd systemctl daemon-reload
fi

printf 'DauerCollect removed. The state directory /var/lib/dauercollect was preserved.\n'
