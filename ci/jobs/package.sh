#!/usr/bin/env bash
# Reproducible packaging and smoke testing of release artifacts (.deb and .tar.gz).
#
# Runs inside the pinned CI image (ci/image), both locally (`ci/run-local.sh package`) and
# in the release workflow (`.github/workflows/release.yml`). Compiles and tests the Release
# binary before packaging, generates the packages, verifies basic install/execution, and
# produces the SHA256SUMS manifest.
# shellcheck source=../lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/../lib.sh"

detect_arch() {
  if command -v dpkg >/dev/null 2>&1; then
    dpkg --print-architecture
    return
  fi
  case "$(uname -m)" in
    x86_64) printf 'amd64' ;;
    aarch64|arm64) printf 'arm64' ;;
    *) uname -m ;;
  esac
}

detect_project_version() {
  awk '/^[[:space:]]*VERSION[[:space:]]+[0-9]+\.[0-9]+\.[0-9]+/ { print $2; exit }' CMakeLists.txt
}

ARCH="$(detect_arch)"
RAW_VERSION="${RELEASE_VERSION:-$(detect_project_version)}"
VERSION="${RAW_VERSION#v}"
[[ -n "$VERSION" ]] || ci_fail "could not determine packaging version"

DIST_DIR="$(realpath "$CI_OUT")/dist"
STAGE_DIR="$(mktemp -d)"
VERIFY_DIR="$(mktemp -d)"
trap 'rm -rf "$STAGE_DIR" "$VERIFY_DIR"' EXIT
mkdir -p "$DIST_DIR"

ci_log "release preset + tests (version ${VERSION}, arch ${ARCH})"
cmake --preset release \
  -DCMAKE_INSTALL_PREFIX=/usr \
  -DDAUERCOLLECT_PACKAGE_VERSION="${VERSION}"
cmake --build --preset release
ci_ctest release --output-junit "$(realpath "$CI_OUT")/junit-release-package.xml"

ci_log "building Debian package (.deb)"
CPACK_OUT="${STAGE_DIR}/cpack"
mkdir -p "$CPACK_OUT"
cpack --config build/release/CPackConfig.cmake -G DEB -B "$CPACK_OUT"

DEB_NAME="dauercollect_${VERSION}_${ARCH}.deb"
[[ -f "${CPACK_OUT}/${DEB_NAME}" ]] ||
  ci_fail "expected .deb package was not generated: ${CPACK_OUT}/${DEB_NAME}"
DEB_FILE="${DIST_DIR}/${DEB_NAME}"
mv "${CPACK_OUT}/${DEB_NAME}" "$DEB_FILE"

ci_log "building portable tarball (.tar.gz)"
TAR_ROOT="dauercollect-${VERSION}-linux-${ARCH}"
cmake --install build/release --prefix "${STAGE_DIR}/${TAR_ROOT}" --strip

# The .tar.gz installs to /usr/local via packaging/install.sh (default); adjust ExecStart.
sed -i 's|^ExecStart=/usr/bin/dauercollect_app|ExecStart=/usr/local/bin/dauercollect_app|' \
  "${STAGE_DIR}/${TAR_ROOT}/lib/systemd/system/dauercollect.service"

BUILD_INFO="${DIST_DIR}/BUILD-INFO-${ARCH}.txt"
{
  printf 'version=%s\n' "$VERSION"
  printf 'arch=%s\n' "$ARCH"
  printf 'commit=%s\n' "${RELEASE_COMMIT:-local}"
  printf 'source_date_epoch=%s\n' "${SOURCE_DATE_EPOCH:-unset}"
  printf 'compiler=%s\n' "$(g++ --version | head -n 1)"
  printf 'cmake=%s\n' "$(cmake --version | head -n 1)"
} >"$BUILD_INFO"
cp "$BUILD_INFO" "${STAGE_DIR}/${TAR_ROOT}/share/doc/dauercollect/BUILD-INFO.txt"

TAR_FILE="${DIST_DIR}/${TAR_ROOT}.tar.gz"
TAR_ARGS=(--sort=name --numeric-owner --owner=0 --group=0)
if [[ -n "${SOURCE_DATE_EPOCH:-}" ]]; then
  TAR_ARGS+=(--mtime="@${SOURCE_DATE_EPOCH}")
fi
tar -C "$STAGE_DIR" "${TAR_ARGS[@]}" -cf - "$TAR_ROOT" | gzip -9n >"$TAR_FILE"

ci_log "smoke-testing .tar.gz"
tar -xzf "$TAR_FILE" -C "$VERIFY_DIR"
EXTRACTED_DIR="${VERIFY_DIR}/${TAR_ROOT}"
[[ -x "${EXTRACTED_DIR}/bin/dauercollect_app" ]] ||
  ci_fail "binary missing from .tar.gz"
[[ -f "${EXTRACTED_DIR}/lib/systemd/system/dauercollect.service" ]] ||
  ci_fail "systemd unit missing from .tar.gz"
grep -q '^ExecStart=/usr/local/bin/dauercollect_app' \
  "${EXTRACTED_DIR}/lib/systemd/system/dauercollect.service" ||
  ci_fail "unexpected ExecStart in .tar.gz systemd unit"

"${EXTRACTED_DIR}/bin/dauercollect_app" --help >/dev/null
SMOKE_JOURNAL="${VERIFY_DIR}/smoke.journal"
"${EXTRACTED_DIR}/bin/dauercollect_app" \
  --source simulated \
  --journal "$SMOKE_JOURNAL" \
  --max-cycles 1 \
  --cycle-interval-ms 1 \
  --broker-host 127.0.0.1 \
  --broker-port 1 >/dev/null 2>&1
[[ -s "$SMOKE_JOURNAL" ]] || ci_fail "smoke test did not write readings to journal"

"${EXTRACTED_DIR}/share/dauercollect/install.sh" \
  --dry-run --no-systemd \
  --prefix "${VERIFY_DIR}/install-prefix" \
  --unit-dir "${VERIFY_DIR}/install-units" >/dev/null

ci_log "smoke-testing .deb"
dpkg-deb --info "$DEB_FILE" >/dev/null
DEB_CONTENTS="$(dpkg-deb --contents "$DEB_FILE")"
grep -q '\./usr/bin/dauercollect_app' <<<"$DEB_CONTENTS" ||
  ci_fail "binary missing from .deb"
grep -q '\./usr/lib/systemd/system/dauercollect.service' <<<"$DEB_CONTENTS" ||
  ci_fail "systemd unit missing from .deb"
dpkg-deb --fsys-tarfile "$DEB_FILE" |
  tar -xOf - ./usr/lib/systemd/system/dauercollect.service |
  grep -q '^ExecStart=/usr/bin/dauercollect_app' ||
  ci_fail "unexpected ExecStart in .deb systemd unit"

ci_log "generating and verifying SHA256SUMS-${ARCH}.txt"
(
  cd "$DIST_DIR"
  sha256sum \
    "$(basename "$TAR_FILE")" \
    "$(basename "$DEB_FILE")" \
    "$(basename "$BUILD_INFO")" \
    >"SHA256SUMS-${ARCH}.txt"
  sha256sum -c "SHA256SUMS-${ARCH}.txt"
)
