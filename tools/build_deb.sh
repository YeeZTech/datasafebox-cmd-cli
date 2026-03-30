#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_NAME="datasafebox-cmd-cli"
APP_DIR="/opt/${PKG_NAME}"
BUILD_DIR="${BUILD_DIR:-${ROOT_DIR}/build}"
ARCH="${ARCH:-$(dpkg --print-architecture)}"
VERSION="${VERSION:-$(sed -n 's/^project(dv VERSION \([0-9][0-9.]*\).*/\1/p' "${ROOT_DIR}/CMakeLists.txt" | head -n 1)}"

if [[ -z "${VERSION}" ]]; then
  VERSION="1.0.5"
fi

DOMAIN_MGR_SERVICE_URL="${DOMAIN_MGR_SERVICE_URL:-https://test-dsbox.dianshudata.com}"
DIANSHU_SSO_SERVICE_URL="${DIANSHU_SSO_SERVICE_URL:-https://test-sso.dianshudata.com}"
CASDOOR_CLIENT_ID="${CASDOOR_CLIENT_ID:?CASDOOR_CLIENT_ID environment variable is required}"
CASDOOR_CLIENT_SECRET="${CASDOOR_CLIENT_SECRET:?CASDOOR_CLIENT_SECRET environment variable is required}"
CASDOOR_ORGANIZATION_NAME="${CASDOOR_ORGANIZATION_NAME:?CASDOOR_ORGANIZATION_NAME environment variable is required}"
CASDOOR_REDIRECT_URI="${CASDOOR_REDIRECT_URI:-https://test-account.dianshudata.com/callback/}"
CASDOOR_STATE_URL="${CASDOOR_STATE_URL:-https://test.dianshudata.com/cliCallback}"
OPENBAO_SERVICE_URL="${OPENBAO_SERVICE_URL:-https://kms.dianshudata.com:8200}"
ENABLE_BACKEND_API="${ENABLE_BACKEND_API:-1}"
DEBUG_LOG="${DEBUG_LOG:-0}"
ENABLE_SYNC_API="${ENABLE_SYNC_API:-0}"

DIST_DIR="${ROOT_DIR}/dist"
STAGE_DIR="${DIST_DIR}/${PKG_NAME}_${VERSION}_${ARCH}"
DEB_WITH_VER="${DIST_DIR}/${PKG_NAME}_${VERSION}_${ARCH}.deb"
DEB_FINAL="${DIST_DIR}/${PKG_NAME}.deb"

echo "[1/5] Configure + build"
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" \
  -DCMAKE_BUILD_TYPE=Release \
  -DDOMAIN_MGR_SERVICE_URL="${DOMAIN_MGR_SERVICE_URL}" \
  -DDIANSHU_SSO_SERVICE_URL="${DIANSHU_SSO_SERVICE_URL}" \
  -DCASDOOR_REDIRECT_URI="${CASDOOR_REDIRECT_URI}" \
  -DCASDOOR_STATE_URL="${CASDOOR_STATE_URL}" \
  -DOPENBAO_SERVICE_URL="${OPENBAO_SERVICE_URL}" \
  -DENABLE_BACKEND_API="${ENABLE_BACKEND_API}" \
  -DDEBUG_LOG="${DEBUG_LOG}" \
  -DENABLE_SYNC_API="${ENABLE_SYNC_API}"
cmake --build "${BUILD_DIR}" -j"$(nproc)"

echo "[2/5] Prepare staging tree"
rm -rf "${STAGE_DIR}"
mkdir -p "${STAGE_DIR}/DEBIAN"
mkdir -p "${STAGE_DIR}${APP_DIR}/bin"
mkdir -p "${STAGE_DIR}${APP_DIR}/lib"
mkdir -p "${STAGE_DIR}${APP_DIR}/include"
mkdir -p "${STAGE_DIR}/usr/bin"

if [[ -f "${ROOT_DIR}/bin/dv" ]]; then
  install -m 0755 "${ROOT_DIR}/bin/dv" "${STAGE_DIR}${APP_DIR}/bin/dv"
elif [[ -f "${BUILD_DIR}/dv" ]]; then
  install -m 0755 "${BUILD_DIR}/dv" "${STAGE_DIR}${APP_DIR}/bin/dv"
else
  echo "ERROR: dv binary not found in ${ROOT_DIR}/bin or ${BUILD_DIR}" >&2
  exit 1
fi

if [[ -d "${ROOT_DIR}/lib" ]]; then
  cp -a "${ROOT_DIR}/lib/." "${STAGE_DIR}${APP_DIR}/lib/" || true
fi

if [[ -d "${ROOT_DIR}/include" ]]; then
  cp -a "${ROOT_DIR}/include/." "${STAGE_DIR}${APP_DIR}/include/" || true
fi

if [[ -d "/usr/local/include" ]]; then
  cp -a /usr/local/include/. "${STAGE_DIR}${APP_DIR}/include/" || true
fi

# Explicitly include key third-party shared libs from /usr/local/lib if present.
shopt -s nullglob
for f in \
  /usr/local/lib/libycrypto*.so* \
  /usr/local/lib/libcrypto_stdeth.so* \
  /usr/local/lib/libterminus.so* \
  /usr/local/lib/libbinary_reader.so* \
  /usr/local/lib/libsecp256k1.so*; do
  install -m 0644 "${f}" "${STAGE_DIR}${APP_DIR}/lib/$(basename "${f}")"
done
shopt -u nullglob

echo "[3/5] Collect runtime dependencies"
declare -A seen
queue=("${STAGE_DIR}${APP_DIR}/bin/dv")

collect_deps() {
  local file="$1"
  ldd "${file}" 2>/dev/null | awk '
    /=> \// {print $3}
    /^\// {print $1}
  ' | sort -u
}

skip_dep() {
  local base="$1"
  case "${base}" in
    linux-vdso.so*|ld-linux*.so*|libc.so*|libm.so*|libpthread.so*|librt.so*|libdl.so*|libnss_*.so*|libresolv.so*)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

while ((${#queue[@]} > 0)); do
  current="${queue[0]}"
  queue=("${queue[@]:1}")

  while IFS= read -r dep; do
    [[ -n "${dep}" && -f "${dep}" ]] || continue
    base="$(basename "${dep}")"
    if skip_dep "${base}"; then
      continue
    fi
    if [[ -n "${seen[${base}]:-}" ]]; then
      continue
    fi
    seen["${base}"]=1
    install -m 0644 "${dep}" "${STAGE_DIR}${APP_DIR}/lib/${base}"
    queue+=("${STAGE_DIR}${APP_DIR}/lib/${base}")
  done < <(collect_deps "${current}")
done

cat > "${STAGE_DIR}/usr/bin/dv" <<'EOF'
#!/bin/sh
APP_ROOT="/opt/datasafebox-cmd-cli"
export LD_LIBRARY_PATH="${APP_ROOT}/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
exec "${APP_ROOT}/bin/dv" "$@"
EOF
chmod 0755 "${STAGE_DIR}/usr/bin/dv"

echo "[4/5] Write DEBIAN/control"
cat > "${STAGE_DIR}/DEBIAN/control" <<EOF
Package: ${PKG_NAME}
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Maintainer: DataSafeBox Team <support@datasafebox.local>
Depends: libc6
Description: DataSafeBox command line tool
 This package installs dv and bundles required third-party libraries
 under /opt/${PKG_NAME}.
EOF
chmod 0644 "${STAGE_DIR}/DEBIAN/control"

echo "[5/5] Build deb"
mkdir -p "${DIST_DIR}"
dpkg-deb --build --root-owner-group "${STAGE_DIR}" "${DEB_WITH_VER}"
cp -f "${DEB_WITH_VER}" "${DEB_FINAL}"

echo
echo "Done."
echo "Deb package:"
echo "  ${DEB_WITH_VER}"
echo "  ${DEB_FINAL}"
echo
echo "Install with:"
echo "  sudo dpkg -i ${DEB_FINAL}"
