#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_NAME="datasafebox-cmd-cli"
VERSION="$(sed -n 's/^project(dv VERSION \([0-9][0-9.]*\).*/\1/p' "${ROOT_DIR}/CMakeLists.txt" | head -n 1)"

if [[ -z "${VERSION}" ]]; then
  VERSION="1.0.5"
fi

DEB_PATH="${ROOT_DIR}/dist/${PKG_NAME}_${VERSION}_amd64.deb"

echo "[1/3] Build deb package"
"${ROOT_DIR}/tools/build_deb.sh"

echo "[2/3] Remove existing package"
apt remove -y "${PKG_NAME}"

echo "[3/3] Install deb package"
if [[ ! -f "${DEB_PATH}" ]]; then
  echo "ERROR: deb package not found: ${DEB_PATH}" >&2
  exit 1
fi
dpkg -i "${DEB_PATH}"

echo "Done."
