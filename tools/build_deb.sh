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
  SENTRY_DSN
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
PACKAGED_MODULE_DIR="${APP_DIR}/share/trammel/${KERNEL_RELEASE}"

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
PACKAGED_MODULE_STAGE_PATH="${STAGE_DIR}${PACKAGED_MODULE_DIR}/trammel.ko"
STAGED_DV_PATH="${STAGE_DIR}${APP_DIR}/bin/dv"
STAGED_WRAPPER_PATH="${STAGE_DIR}/usr/bin/dv"

write_templates() {
  cat > "${STAGE_DIR}/DEBIAN/templates" <<'EOF'
Template: datasafebox-cmd-cli/kernel_mismatch
Type: note
Description: datasafebox-cmd-cli kernel version mismatch
 datasafebox-cmd-cli was built for kernel ${expected_kernel_release}, but the current kernel is ${current_kernel_release}.
 .
 Select "Yes" in the next step to install only the CLI and skip the trammel kernel module. The CLI-only installation will not provide /dev/trammel.

Template: datasafebox-cmd-cli/install_cli_only
Type: boolean
Default: false
Description: Install datasafebox-cmd-cli without the trammel kernel module?
 The current kernel (${current_kernel_release}) does not match the package kernel (${expected_kernel_release}).
 .
 Choosing "Yes" installs only the CLI under /opt/datasafebox-cmd-cli and skips installing trammel.ko and the autoload configuration.
 .
 Choosing "No" aborts the installation.
EOF
  chmod 0644 "${STAGE_DIR}/DEBIAN/templates"
}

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

assert_file_contains_literal() {
  local file="$1"
  local expected="$2"
  if ! grep -F -- "${expected}" "${file}" >/dev/null; then
    fail "generated file ${file} is missing expected content: ${expected}"
  fi
}

assert_file_not_contains_literal() {
  local file="$1"
  local unexpected="$2"
  if grep -F -- "${unexpected}" "${file}" >/dev/null; then
    fail "generated file ${file} contains unexpected content: ${unexpected}"
  fi
}

validate_maintainer_scripts() {
  local preinst_path="${STAGE_DIR}/DEBIAN/preinst"
  local postinst_path="${STAGE_DIR}/DEBIAN/postinst"
  local prerm_path="${STAGE_DIR}/DEBIAN/prerm"
  local postrm_path="${STAGE_DIR}/DEBIAN/postrm"

  assert_file_contains_literal "${preinst_path}" 'case "${1:-}" in'
  assert_file_contains_literal "${preinst_path}" 'CURRENT_KERNEL_RELEASE="$(uname -r)"'
  assert_file_contains_literal "${preinst_path}" 'if [ "${DATASAFEBOX_CMD_CLI_ONLY_INSTALL:-0}" = "1" ]; then'
  assert_file_contains_literal "${preinst_path}" 'if [ "${DEBIAN_FRONTEND:-}" = "noninteractive" ]'

  assert_file_contains_literal "${postinst_path}" 'case "${1:-}" in'
  assert_file_contains_literal "${postinst_path}" 'db_get "${QUESTION}" || true'
  assert_file_contains_literal "${postinst_path}" 'AUTOLOAD_CONF="/etc/modules-load.d/${PKG_NAME}-trammel.conf"'

  assert_file_contains_literal "${prerm_path}" 'case "${1:-}" in'
  assert_file_not_contains_literal "${prerm_path}" 'case "" in'

  assert_file_contains_literal "${postrm_path}" 'case "${1:-}" in'
  assert_file_contains_literal "${postrm_path}" 'if [ "${1:-}" = "purge" ]'
  assert_file_contains_literal "${postrm_path}" 'AUTOLOAD_CONF="/etc/modules-load.d/${PKG_NAME}-trammel.conf"'
}

write_preinst() {
  cat > "${STAGE_DIR}/DEBIAN/preinst" <<EOF
#!/bin/sh
set -e
. /usr/share/debconf/confmodule

PKG_NAME='${PKG_NAME}'
EXPECTED_KERNEL_RELEASE='${KERNEL_RELEASE}'
QUESTION='datasafebox-cmd-cli/install_cli_only'
NOTE='datasafebox-cmd-cli/kernel_mismatch'
CURRENT_KERNEL_RELEASE="\$(uname -r)"

warn() {
  echo "WARNING: \$*" >&2
}

fail() {
  echo "ERROR: \$*" >&2
  db_stop || true
  exit 1
}

show_cli_only_retry_hint() {
  echo "Re-run with: DATASAFEBOX_CMD_CLI_ONLY_INSTALL=1 dpkg -i <package.deb>" >&2
}

case "\${1:-}" in
  install|upgrade)
    ;;
  *)
    db_stop || true
    exit 0
    ;;
esac

db_set "\${QUESTION}" false || true

if [ "\${CURRENT_KERNEL_RELEASE}" = "\${EXPECTED_KERNEL_RELEASE}" ]; then
  db_stop || true
  exit 0
fi

db_subst "\${NOTE}" expected_kernel_release "\${EXPECTED_KERNEL_RELEASE}" || true
db_subst "\${NOTE}" current_kernel_release "\${CURRENT_KERNEL_RELEASE}" || true
db_subst "\${QUESTION}" expected_kernel_release "\${EXPECTED_KERNEL_RELEASE}" || true
db_subst "\${QUESTION}" current_kernel_release "\${CURRENT_KERNEL_RELEASE}" || true

if [ "\${DATASAFEBOX_CMD_CLI_ONLY_INSTALL:-0}" = "1" ]; then
  db_set "\${QUESTION}" true || true
  warn "\${PKG_NAME} was built for kernel \${EXPECTED_KERNEL_RELEASE}, current kernel is \${CURRENT_KERNEL_RELEASE}."
  warn "Continuing with CLI-only installation because DATASAFEBOX_CMD_CLI_ONLY_INSTALL=1."
  db_stop || true
  exit 0
fi

if [ "\${DEBIAN_FRONTEND:-}" = "noninteractive" ] || { [ ! -t 0 ] && [ ! -t 1 ] && [ ! -t 2 ]; }; then
  echo "ERROR: \${PKG_NAME} was built for kernel \${EXPECTED_KERNEL_RELEASE}, current kernel is \${CURRENT_KERNEL_RELEASE}." >&2
  echo "ERROR: No interactive confirmation is available, so the installation cannot continue." >&2
  show_cli_only_retry_hint
  db_stop || true
  exit 1
fi

db_fset "\${NOTE}" seen false || true
db_input critical "\${NOTE}" || true
db_go || true

db_fset "\${QUESTION}" seen false || true
db_input critical "\${QUESTION}" || true
db_go || true
db_get "\${QUESTION}" || true

if [ "\${RET:-false}" = "true" ]; then
  warn "\${PKG_NAME} will be installed without the trammel kernel module."
  db_stop || true
  exit 0
fi

echo "ERROR: \${PKG_NAME} only supports kernel \${EXPECTED_KERNEL_RELEASE}, current kernel is \${CURRENT_KERNEL_RELEASE}." >&2
show_cli_only_retry_hint
db_stop || true
exit 1
EOF
  chmod 0755 "${STAGE_DIR}/DEBIAN/preinst"
}

write_postinst() {
  cat > "${STAGE_DIR}/DEBIAN/postinst" <<EOF
#!/bin/sh
set -e
. /usr/share/debconf/confmodule

PKG_NAME='${PKG_NAME}'
KERNEL_RELEASE='${KERNEL_RELEASE}'
QUESTION='datasafebox-cmd-cli/install_cli_only'
MODULE_INSTALL_DIR='${MODULE_INSTALL_DIR}'
SYSTEM_MODULE_PATH='${MODULE_INSTALL_DIR}/trammel.ko'
PACKAGED_MODULE_PATH='${PACKAGED_MODULE_DIR}/trammel.ko'
AUTOLOAD_CONF="/etc/modules-load.d/\${PKG_NAME}-trammel.conf"

warn() {
  echo "WARNING: \$*" >&2
}

fail() {
  echo "ERROR: \$*" >&2
  db_stop || true
  exit 1
}

module_is_loaded() {
  lsmod | grep -q '^trammel '
}

unload_module() {
  if module_is_loaded; then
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

run_depmod_required() {
  if ! depmod "\${KERNEL_RELEASE}"; then
    fail "depmod failed for \${KERNEL_RELEASE}."
  fi
}

run_depmod_if_possible() {
  if [ -d "/lib/modules/\${KERNEL_RELEASE}" ] && ! depmod "\${KERNEL_RELEASE}"; then
    warn "depmod failed for \${KERNEL_RELEASE}."
  fi
}

cleanup_module_artifacts() {
  if module_is_loaded; then
    if ! unload_module; then
      fail "failed to unload existing trammel module."
    fi
  fi

  if module_is_loaded; then
    fail "existing trammel module is still loaded after unload attempt."
  fi

  rm -f "\${AUTOLOAD_CONF}"
  rm -f "\${SYSTEM_MODULE_PATH}"
  run_depmod_if_possible
}

case "\${1:-}" in
  configure|reconfigure)
    db_get "\${QUESTION}" || true

    if [ "\${RET:-false}" = "true" ]; then
      cleanup_module_artifacts
      warn "\${PKG_NAME} installed in CLI-only mode. /dev/trammel will not be available."
      db_stop || true
      exit 0
    fi

    if module_is_loaded; then
      if ! unload_module; then
        fail "failed to unload existing trammel module."
      fi
    fi

    if module_is_loaded; then
      fail "existing trammel module is still loaded after unload attempt."
    fi

    if [ ! -f "\${PACKAGED_MODULE_PATH}" ]; then
      fail "packaged trammel kernel module is missing: \${PACKAGED_MODULE_PATH}."
    fi

    mkdir -p "\${MODULE_INSTALL_DIR}" /etc/modules-load.d
    install -m 0644 "\${PACKAGED_MODULE_PATH}" "\${SYSTEM_MODULE_PATH}"
    printf 'trammel\n' > "\${AUTOLOAD_CONF}"
    run_depmod_required

    if ! modprobe trammel; then
      if ! insmod "\${SYSTEM_MODULE_PATH}"; then
        fail "failed to load trammel kernel module."
      fi
    fi

    if ! wait_for_device; then
      fail "/dev/trammel was not created after loading trammel."
    fi
    ;;
esac
db_stop || true
EOF
  chmod 0755 "${STAGE_DIR}/DEBIAN/postinst"
}

write_prerm() {
  cat > "${STAGE_DIR}/DEBIAN/prerm" <<EOF
#!/bin/sh
set -eu

PKG_NAME='${PKG_NAME}'

fail() {
  echo "ERROR: \$*" >&2
  exit 1
}

module_is_loaded() {
  lsmod | grep -q '^trammel '
}

unload_module() {
  if module_is_loaded; then
    modprobe -r trammel >/dev/null 2>&1 || rmmod trammel >/dev/null 2>&1
  fi
}

case "\${1:-}" in
  remove|upgrade)
    if module_is_loaded; then
      if ! unload_module; then
        fail "failed to unload trammel module."
      fi
    fi

    if module_is_loaded; then
      fail "trammel module is still loaded after unload attempt."
    fi
    ;;
esac
EOF
  chmod 0755 "${STAGE_DIR}/DEBIAN/prerm"
}

write_postrm() {
  cat > "${STAGE_DIR}/DEBIAN/postrm" <<EOF
#!/bin/sh
set -e

PKG_NAME='${PKG_NAME}'
KERNEL_RELEASE='${KERNEL_RELEASE}'
SYSTEM_MODULE_PATH='${MODULE_INSTALL_DIR}/trammel.ko'
AUTOLOAD_CONF="/etc/modules-load.d/\${PKG_NAME}-trammel.conf"

warn() {
  echo "WARNING: \$*" >&2
}

run_depmod_if_possible() {
  if [ -d "/lib/modules/\${KERNEL_RELEASE}" ] && ! depmod "\${KERNEL_RELEASE}"; then
    warn "depmod failed for \${KERNEL_RELEASE}."
  fi
}

case "\${1:-}" in
  remove|purge|upgrade|failed-upgrade|abort-install|abort-upgrade|disappear)
    rm -f "\${AUTOLOAD_CONF}"
    rm -f "\${SYSTEM_MODULE_PATH}"
    run_depmod_if_possible
    ;;
esac

if [ "\${1:-}" = "purge" ] && [ -e /usr/share/debconf/confmodule ]; then
  . /usr/share/debconf/confmodule
  db_purge || true
  db_stop || true
fi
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
  -DSENTRY_DSN="${SENTRY_DSN}" \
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
mkdir -p "${STAGE_DIR}${PACKAGED_MODULE_DIR}"
mkdir -p "${STAGE_DIR}/usr/bin"

install -m 0755 "${DV_BIN_SOURCE}" "${STAGED_DV_PATH}"

DV_SHA256="$(sha256sum "${STAGED_DV_PATH}" | awk '{print $1}')"
validate_sha256 "${DV_SHA256}"

echo "[3/7] Build trammel kernel module"
echo "Target kernel release: ${KERNEL_RELEASE}"
echo "Packaged dv SHA-256: ${DV_SHA256}"
make -C "${TRAMMEL_DIR}" clean module \
  KDIR="${KERNEL_BUILD_DIR}" \
  DVAGENT_HASH_OVERRIDE="${DV_SHA256}"

TRAMMEL_KO_SOURCE="${TRAMMEL_DIR}/trammel.ko"
if [[ ! -f "${TRAMMEL_KO_SOURCE}" ]]; then
  fail "trammel kernel module was not generated: ${TRAMMEL_KO_SOURCE}"
fi
if ! strings -a "${TRAMMEL_KO_SOURCE}" | grep -Fx -- "${DV_SHA256}" >/dev/null; then
  fail "trammel.ko does not embed the expected dv SHA-256"
fi

install -m 0644 "${TRAMMEL_KO_SOURCE}" "${PACKAGED_MODULE_STAGE_PATH}"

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
Pre-Depends: debconf (>= 0.5) | debconf-2.0
Depends: libc6, kmod
Description: DataSafeBox command line tool
 This package installs dv, bundles required third-party libraries
 under /opt/${PKG_NAME}, and carries a trammel kernel module built for
 Linux ${KERNEL_RELEASE}. The module is deployed during installation
 only when the target system chooses a full install.
EOF
chmod 0644 "${STAGE_DIR}/DEBIAN/control"

echo "[6/7] Write maintainer scripts"
write_templates
write_preinst
write_postinst
write_prerm
write_postrm
validate_maintainer_scripts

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
