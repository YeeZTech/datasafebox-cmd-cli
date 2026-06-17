#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_NAME="datasafebox-cmd-cli"
ARCH="${ARCH:-$(dpkg --print-architecture)}"
VERSION="$(sed -n 's/^project(dv VERSION \([0-9][0-9.]*\).*/\1/p' "${ROOT_DIR}/CMakeLists.txt" | head -n 1)"
BUILD_ENV=""

if [[ -z "${VERSION}" ]]; then
  VERSION="1.0.1"
fi

fail() {
  echo "ERROR: $*" >&2
  exit 1
}

usage() {
  cat <<EOF
Usage: $(basename "$0") --env <test|prod>
EOF
}

parse_args() {
  while (($# > 0)); do
    case "$1" in
      --env)
        shift
        [[ $# -gt 0 ]] || fail "missing value for --env"
        BUILD_ENV="$1"
        ;;
      --env=*)
        BUILD_ENV="${1#*=}"
        ;;
      -h|--help)
        usage
        exit 0
        ;;
      *)
        fail "unknown argument: $1"
        ;;
    esac
    shift
  done

  case "${BUILD_ENV}" in
    test|prod)
      ;;
    "")
      fail "missing required argument --env <test|prod>"
      ;;
    *)
      fail "invalid --env value '${BUILD_ENV}', expected 'test' or 'prod'"
      ;;
  esac
}

parse_args "$@"

DEB_PATH="${ROOT_DIR}/dist/${PKG_NAME}_${VERSION}_${BUILD_ENV}_${ARCH}.deb"

echo "[1/2] Build deb package"
"${ROOT_DIR}/tools/build_deb.sh" --env "${BUILD_ENV}"

echo "[2/2] Install deb package (in-place upgrade)"
if [[ ! -f "${DEB_PATH}" ]]; then
  fail "deb package not found: ${DEB_PATH}"
fi

# Route A: never remove-then-install. A direct dpkg -i performs an in-place
# upgrade (old prerm keeps the running module, new postinst stages the new
# build). The self-pinned trammel module is never force-unloaded; if it was
# already loaded, the new module activates on the next reboot.
if ! dpkg -i "${DEB_PATH}"; then
  apt-get install -f -y
fi

echo "Done."
echo "NOTE: if the trammel module was already loaded, the new build is staged;"
echo "      reboot to activate it."
