#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_NAME="datasafebox-cmd-cli"
ARCH="${ARCH:-$(dpkg --print-architecture)}"
VERSION="$(sed -n 's/^project(dv VERSION \([0-9][0-9.]*\).*/\1/p' "${ROOT_DIR}/CMakeLists.txt" | head -n 1)"
DSCC_DIR="${DSCC_DIR:-}"
TRAMMEL_DIR="${TRAMMEL_DIR:-}"

if [[ -z "${VERSION}" ]]; then
  VERSION="1.0.1"
fi

fail() {
  echo "ERROR: $*" >&2
  exit 1
}

usage() {
  cat <<EOF
Usage: $(basename "$0") [--dscc-dir DIR] [--trammel-dir DIR]

Build the single dual-environment ${PKG_NAME} package via tools/build_deb.sh,
then reinstall it (removing any previously installed package first). The runtime
environment is selected at run time via \`dv config use <test|prod>\`, \`--env\`,
or the DV_ENV variable.

Options:
  --dscc-dir DIR     Forwarded to build_deb.sh as the DSCC SDK path.
                     Falls back to the DSCC_DIR env var.
  --trammel-dir DIR  Forwarded to build_deb.sh as the trammel sources path.
                     Falls back to the TRAMMEL_DIR env var.
EOF
}

parse_args() {
  while (($# > 0)); do
    case "$1" in
      --dscc-dir)
        shift
        [[ $# -gt 0 ]] || fail "missing value for --dscc-dir"
        DSCC_DIR="$1"
        ;;
      --dscc-dir=*)
        DSCC_DIR="${1#*=}"
        ;;
      --trammel-dir)
        shift
        [[ $# -gt 0 ]] || fail "missing value for --trammel-dir"
        TRAMMEL_DIR="$1"
        ;;
      --trammel-dir=*)
        TRAMMEL_DIR="${1#*=}"
        ;;
      --env)
        shift
        [[ $# -gt 0 ]] || fail "missing value for --env"
        echo "WARNING: --env is deprecated and ignored; the package bundles both test and prod." >&2
        ;;
      --env=*)
        echo "WARNING: --env is deprecated and ignored; the package bundles both test and prod." >&2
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
}

package_is_installed() {
  local pkg="$1"
  dpkg-query -W -f='${Status}' "${pkg}" 2>/dev/null | grep -q '^install ok installed$'
}

parse_args "$@"

# 把 DSCC_DIR / TRAMMEL_DIR 透传给 build_deb.sh（仅当非空）。
BUILD_DEB_ARGS=()
[[ -n "${DSCC_DIR}" ]] && BUILD_DEB_ARGS+=(--dscc-dir "${DSCC_DIR}")
[[ -n "${TRAMMEL_DIR}" ]] && BUILD_DEB_ARGS+=(--trammel-dir "${TRAMMEL_DIR}")

DEB_PATH="${ROOT_DIR}/dist/${PKG_NAME}_${VERSION}_${ARCH}.deb"

echo "[1/3] Build deb package"
"${ROOT_DIR}/tools/build_deb.sh" ${BUILD_DEB_ARGS[@]+"${BUILD_DEB_ARGS[@]}"}

echo "[2/3] Remove existing packages"
if package_is_installed "${PKG_NAME}"; then
  apt-get remove -y "${PKG_NAME}"
fi

echo "[3/3] Install deb package"
if [[ ! -f "${DEB_PATH}" ]]; then
  fail "deb package not found: ${DEB_PATH}"
fi

if ! dpkg -i "${DEB_PATH}"; then
  apt-get install -f -y
fi

echo "Done."
