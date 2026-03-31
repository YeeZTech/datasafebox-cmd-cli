#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_NAME="datasafebox-cmd-cli"
APP_DIR="/opt/${PKG_NAME}"
TRAMMEL_DIR="${ROOT_DIR}/trammel_lkm"
BUILD_ENV_DIR="${ROOT_DIR}/tools/build_env"
BUILD_DIR="${BUILD_DIR:-${ROOT_DIR}/build}"
ARCH="${ARCH:-$(dpkg --print-architecture)}"
VERSION="${VERSION:-$(sed -n 's/^project(dv VERSION \([0-9][0-9.]*\).*/\1/p' "${ROOT_DIR}/CMakeLists.txt" | head -n 1)}"
KERNEL_RELEASE="${KERNEL_RELEASE:-$(uname -r)}"
KERNEL_BUILD_DIR="/lib/modules/${KERNEL_RELEASE}/build"

if [[ -z "${VERSION}" ]]; then
  VERSION="1.0.0"
fi

CONFIG_KEYS=(
  DOMAIN_MGR_SERVICE_URL
  DIANSHU_SSO_SERVICE_URL
  CASDOOR_CLIENT_ID
  CASDOOR_CLIENT_SECRET
  CASDOOR_ORGANIZATION_NAME
  CASDOOR_REDIRECT_URI
  CASDOOR_STATE_URL
  OPENBAO_SERVICE_URL
  ENABLE_BACKEND_API
  DEBUG_LOG
  ENABLE_SYNC_API
)
BOOLEAN_KEYS=(
  ENABLE_BACKEND_API
  DEBUG_LOG
  ENABLE_SYNC_API
)
BUILD_ENV=""
ENV_FILE=""
ENV_EXAMPLE_FILE=""

MODULE_INSTALL_DIR="/lib/modules/${KERNEL_RELEASE}/extra"

fail() {
  echo "ERROR: $*" >&2
  exit 1
}

usage() {
  cat <<EOF
Usage: $(basename "$0") --env <test|prod>

Build the ${PKG_NAME} deb package using the selected environment profile.

Required profile files:
  ${BUILD_ENV_DIR}/test.env
  ${BUILD_ENV_DIR}/prod.env

Template files:
  ${BUILD_ENV_DIR}/test.env.example
  ${BUILD_ENV_DIR}/prod.env.example

Environment variables exported before invoking this script override values from
the selected profile file.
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

  ENV_FILE="${BUILD_ENV_DIR}/${BUILD_ENV}.env"
  ENV_EXAMPLE_FILE="${BUILD_ENV_DIR}/${BUILD_ENV}.env.example"
}

load_build_profile() {
  local key
  local -A preserved_values=()
  local -A preserved_is_set=()

  if [[ ! -f "${ENV_FILE}" ]]; then
    fail "profile file not found: ${ENV_FILE}. Copy ${ENV_EXAMPLE_FILE} to ${ENV_FILE} and fill in real values."
  fi

  for key in "${CONFIG_KEYS[@]}"; do
    if [[ ${!key+x} == x ]]; then
      preserved_is_set["${key}"]=1
      preserved_values["${key}"]="${!key}"
    fi
  done

  set -a
  # shellcheck disable=SC1090
  source "${ENV_FILE}"
  set +a

  for key in "${CONFIG_KEYS[@]}"; do
    if [[ -n "${preserved_is_set[${key}]:-}" ]]; then
      printf -v "${key}" '%s' "${preserved_values[${key}]}"
      export "${key}"
    fi
  done
}

validate_required_value() {
  local key="$1"
  if [[ -z "${!key:-}" ]]; then
    fail "${key} must be set via ${ENV_FILE} or the shell environment"
  fi
}

validate_boolean_value() {
  local key="$1"
  case "${!key:-}" in
    0|1)
      ;;
    *)
      fail "${key} must be 0 or 1, got '${!key:-}'"
      ;;
  esac
}

parse_args "$@"
load_build_profile

for key in "${CONFIG_KEYS[@]}"; do
  validate_required_value "${key}"
done

for key in "${BOOLEAN_KEYS[@]}"; do
  validate_boolean_value "${key}"
done

export CASDOOR_CLIENT_ID CASDOOR_CLIENT_SECRET CASDOOR_ORGANIZATION_NAME

DIST_DIR="${ROOT_DIR}/dist"
STAGE_DIR="${DIST_DIR}/${PKG_NAME}_${VERSION}_${BUILD_ENV}_${ARCH}"
DEB_WITH_VER="${DIST_DIR}/${PKG_NAME}_${VERSION}_${BUILD_ENV}_${ARCH}.deb"
DEB_FINAL="${DIST_DIR}/${PKG_NAME}_${BUILD_ENV}.deb"
MODULE_STAGE_PATH="${STAGE_DIR}${MODULE_INSTALL_DIR}/trammel.ko"
MODULE_AUTOLOAD_CONF="${STAGE_DIR}/etc/modules-load.d/${PKG_NAME}-trammel.conf"
STAGED_DV_PATH="${STAGE_DIR}${APP_DIR}/bin/dv"
STAGED_WRAPPER_PATH="${STAGE_DIR}/usr/bin/dv"

resolve_dv_binary() {
  if [[ -f "${ROOT_DIR}/bin/dv" ]]; then
    printf '%s\n' "${ROOT_DIR}/bin/dv"
    return 0
  fi
  if [[ -f "${BUILD_DIR}/dv" ]]; then
    printf '%s\n' "${BUILD_DIR}/dv"
    return 0
  fi
  fail "dv binary not found in ${ROOT_DIR}/bin or ${BUILD_DIR}"
}

validate_sha256() {
  local sha="$1"
  if [[ ! "${sha}" =~ ^[0-9a-f]{64}$ ]]; then
    fail "invalid SHA-256 value: ${sha}"
  fi
}

write_preinst() {
  cat > "${STAGE_DIR}/DEBIAN/preinst" <<EOF
#!/bin/sh
set -eu

EXPECTED_KERNEL_RELEASE='${KERNEL_RELEASE}'
CURRENT_KERNEL_RELEASE="\$(uname -r)"

if [ "\${CURRENT_KERNEL_RELEASE}" != "\${EXPECTED_KERNEL_RELEASE}" ]; then
  echo "ERROR: ${PKG_NAME} only supports kernel \${EXPECTED_KERNEL_RELEASE}, current kernel is \${CURRENT_KERNEL_RELEASE}." >&2
  exit 1
fi
EOF
  chmod 0755 "${STAGE_DIR}/DEBIAN/preinst"
}

write_postinst() {
  cat > "${STAGE_DIR}/DEBIAN/postinst" <<EOF
#!/bin/sh
set -eu

KERNEL_RELEASE='${KERNEL_RELEASE}'
MODULE_PATH='${MODULE_INSTALL_DIR}/trammel.ko'

unload_module() {
  if lsmod | grep -q '^trammel '; then
    modprobe -r trammel >/dev/null 2>&1 || rmmod trammel >/dev/null 2>&1
  fi
}

wait_for_device() {
  attempt=0
  while [ "\${attempt}" -lt 20 ]; do
    if [ -e /dev/trammel ]; then
      return 0
    fi
    sleep 0.1
    attempt=\$((attempt + 1))
  done
  return 1
}

case "\${1:-}" in
  configure)
    depmod "\${KERNEL_RELEASE}"

    if lsmod | grep -q '^trammel '; then
      if ! unload_module; then
        echo "ERROR: failed to unload existing trammel module." >&2
        exit 1
      fi
    fi

    if lsmod | grep -q '^trammel '; then
      echo "ERROR: existing trammel module is still loaded after unload attempt." >&2
      exit 1
    fi

    if ! modprobe trammel; then
      if ! insmod "\${MODULE_PATH}"; then
        echo "ERROR: failed to load trammel kernel module." >&2
        exit 1
      fi
    fi

    if ! wait_for_device; then
      echo "ERROR: /dev/trammel was not created after loading trammel." >&2
      exit 1
    fi
    ;;
esac
EOF
  chmod 0755 "${STAGE_DIR}/DEBIAN/postinst"
}

write_prerm() {
  cat > "${STAGE_DIR}/DEBIAN/prerm" <<'EOF'
#!/bin/sh
set -eu

unload_module() {
  if lsmod | grep -q '^trammel '; then
    modprobe -r trammel >/dev/null 2>&1 || rmmod trammel >/dev/null 2>&1
  fi
}

case "${1:-}" in
  remove|upgrade)
    if lsmod | grep -q '^trammel '; then
      if ! unload_module; then
        echo "ERROR: failed to unload trammel module." >&2
        exit 1
      fi
    fi

    if lsmod | grep -q '^trammel '; then
      echo "ERROR: trammel module is still loaded after unload attempt." >&2
      exit 1
    fi
    ;;
esac
EOF
  chmod 0755 "${STAGE_DIR}/DEBIAN/prerm"
}

write_postrm() {
  cat > "${STAGE_DIR}/DEBIAN/postrm" <<EOF
#!/bin/sh
set -eu

KERNEL_RELEASE='${KERNEL_RELEASE}'

case "\${1:-}" in
  remove|purge|upgrade|failed-upgrade|disappear)
    if ! depmod "\${KERNEL_RELEASE}"; then
      echo "WARNING: depmod failed for \${KERNEL_RELEASE}." >&2
    fi
    ;;
esac
EOF
  chmod 0755 "${STAGE_DIR}/DEBIAN/postrm"
}

echo "Build environment: ${BUILD_ENV}"
echo "Using profile: ${ENV_FILE}"
echo "[1/7] Configure + build"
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

if [[ ! -d "${TRAMMEL_DIR}" ]]; then
  fail "trammel kernel module directory not found: ${TRAMMEL_DIR}"
fi
if [[ ! -d "${KERNEL_BUILD_DIR}" ]]; then
  fail "kernel build directory not found: ${KERNEL_BUILD_DIR}"
fi

DV_BIN_SOURCE="$(resolve_dv_binary)"

echo "[2/7] Prepare staging tree"
rm -rf "${STAGE_DIR}"
mkdir -p "${STAGE_DIR}/DEBIAN"
mkdir -p "${STAGE_DIR}${APP_DIR}/bin"
mkdir -p "${STAGE_DIR}${APP_DIR}/lib"
mkdir -p "${STAGE_DIR}${APP_DIR}/include"
mkdir -p "${STAGE_DIR}/usr/bin"
mkdir -p "${STAGE_DIR}${MODULE_INSTALL_DIR}"
mkdir -p "${STAGE_DIR}/etc/modules-load.d"

install -m 0755 "${DV_BIN_SOURCE}" "${STAGED_DV_PATH}"

DV_SHA256="$(sha256sum "${STAGED_DV_PATH}" | awk '{print $1}')"
validate_sha256 "${DV_SHA256}"

echo "[3/7] Build trammel kernel module"
echo "Target kernel release: ${KERNEL_RELEASE}"
echo "Packaged dv SHA-256: ${DV_SHA256}"
make -C "${TRAMMEL_DIR}" clean module \
  KERNEL_RELEASE="${KERNEL_RELEASE}" \
  DVAGENT_HASH_OVERRIDE="${DV_SHA256}"

TRAMMEL_KO_SOURCE="${TRAMMEL_DIR}/trammel.ko"
if [[ ! -f "${TRAMMEL_KO_SOURCE}" ]]; then
  fail "trammel kernel module was not generated: ${TRAMMEL_KO_SOURCE}"
fi
if ! strings -a "${TRAMMEL_KO_SOURCE}" | grep -Fx -- "${DV_SHA256}" >/dev/null; then
  fail "trammel.ko does not embed the expected dv SHA-256"
fi

install -m 0644 "${TRAMMEL_KO_SOURCE}" "${MODULE_STAGE_PATH}"
printf 'trammel\n' > "${MODULE_AUTOLOAD_CONF}"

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

echo "[4/7] Collect runtime dependencies"
declare -A seen
queue=("${STAGED_DV_PATH}")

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

cat > "${STAGED_WRAPPER_PATH}" <<'EOF'
#!/bin/sh
APP_ROOT="/opt/datasafebox-cmd-cli"
export LD_LIBRARY_PATH="${APP_ROOT}/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
exec "${APP_ROOT}/bin/dv" "$@"
EOF
chmod 0755 "${STAGED_WRAPPER_PATH}"

echo "[5/7] Write package metadata"
cat > "${STAGE_DIR}/DEBIAN/control" <<EOF
Package: ${PKG_NAME}
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Maintainer: DataSafeBox Team <support@datasafebox.local>
Depends: libc6, kmod
Description: DataSafeBox command line tool
 This package installs dv, bundles required third-party libraries
 under /opt/${PKG_NAME}, and installs the trammel kernel module for
 Linux ${KERNEL_RELEASE}.
EOF
chmod 0644 "${STAGE_DIR}/DEBIAN/control"

echo "[6/7] Write maintainer scripts"
write_preinst
write_postinst
write_prerm
write_postrm

echo "[7/7] Build deb"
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
