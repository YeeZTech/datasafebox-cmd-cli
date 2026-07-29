#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PKG_NAME="datasafebox-cmd-cli"
MODULE_NAME="trammel"
APP_DIR="/opt/${PKG_NAME}"
TRAMMEL_DIR="${TRAMMEL_DIR:-${ROOT_DIR}/trammel_lkm}"
DSCC_DIR="${DSCC_DIR:-}"
BUILD_ENV_DIR="${ROOT_DIR}/tools/build_env"
BUILD_DIR="${BUILD_DIR:-${ROOT_DIR}/build}"
ARCH="${ARCH:-$(dpkg --print-architecture)}"
VERSION="${VERSION:-$(sed -n 's/^project(dv VERSION \([0-9][0-9.]*\).*/\1/p' "${ROOT_DIR}/CMakeLists.txt" | head -n 1)}"
TRAMMEL_OBFUSCATE="${TRAMMEL_OBFUSCATE:-1}"
TRAMMEL_BUNDLE_SOURCES=(
  setup.c
  hook.c
  hook_util.c
  syscall.c
  util.c
  fs.c
  pipe.c
  domain.c
  whitelist.c
  net.c
  shm.c
  trammel_dev.c
  trammel_genl.c
)
TRAMMEL_FLATTEN_HEADERS=(
  config.h
  kernel_compat.h
  common.h
  domain.h
  err_code.h
  hook.h
  hook_util.h
  log.h
  pipe.h
  syscall.h
  trammel_dev.h
  trammel_genl.h
  util.h
  whitelist.h
)

if [[ -z "${VERSION}" ]]; then
  VERSION="1.0.1"
fi

# 单个 dv 二进制内置 test/prod 两套端点配置，打包时同时注入两套（前缀 PROD_/TEST_）。
# 这些是 CLI CMake 实际消费的编译期端点；.env 中其余字段（Sentry/maintenance/
# enable 开关等）当前 CLI 构建未使用，故不再传入 cmake。
PROFILE_KEYS=(
  DOMAIN_MGR_SERVICE_URL
  DIANSHU_SSO_SERVICE_URL
  OPENBAO_SERVICE_URL
  CASDOOR_CLIENT_ID
  CASDOOR_REDIRECT_URI
  CASDOOR_STATE_URL
  TRANSFER_SIGNAL_URL
)
BUILD_ENV=""

DIST_DIR="${ROOT_DIR}/dist"
STAGE_DIR=""
DEB_FINAL=""
DISPLAY_DEB_FINAL=""
OBFUSCATION_MAP_PATH=""

STAGED_DV_PATH=""
STAGED_WRAPPER_PATH=""
DKMS_SOURCE_DIR="/usr/src/${MODULE_NAME}-${VERSION}"
DKMS_STAGE_SOURCE_DIR=""
HELPER_DIR="/usr/lib/${PKG_NAME}"
HELPER_STAGE_DIR=""
OBFUSCATE_SCRIPT="${ROOT_DIR}/tools/obfuscate_trammel.py"

fail() {
  echo "ERROR: $*" >&2
  exit 1
}

cleanup_stage_dir() {
  if [[ -n "${STAGE_DIR}" && -d "${STAGE_DIR}" ]]; then
    rm -rf "${STAGE_DIR}"
  fi
}

trap cleanup_stage_dir EXIT

usage() {
  cat <<EOF
Usage: $(basename "$0") [--dscc-dir DIR] [--trammel-dir DIR]

Build a single ${PKG_NAME} deb package that bundles BOTH the test and prod
environment profiles. The runtime environment is selected by the user via
\`dv config use <test|prod>\`, \`--env\`, or the DV_ENV variable.

Options:
  --dscc-dir DIR     Path to the DSCC SDK (passed to cmake as -DDSCC_DIR).
                     Falls back to the DSCC_DIR env var, then the build cache.
  --trammel-dir DIR  Path to the complete trammel kernel-module sources.
                     Falls back to the TRAMMEL_DIR env var, then
                     ${ROOT_DIR}/trammel_lkm.

Required profile files (both):
  ${BUILD_ENV_DIR}/prod.env
  ${BUILD_ENV_DIR}/test.env

Template files:
  ${BUILD_ENV_DIR}/prod.env.example
  ${BUILD_ENV_DIR}/test.env.example

(\`--env\` is accepted for backward compatibility but ignored.)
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

  if [[ -n "${BUILD_ENV}" ]]; then
    echo "WARNING: --env is deprecated and ignored; the package now bundles both test and prod." >&2
  fi
}

# 把单个环境的 .env 中 PROFILE_KEYS 读入带前缀的变量（PROD_* / TEST_*）。
# 在子 shell 中 source，避免两套配置互相污染。
load_profile_prefixed() {
  local env_name="$1" prefix="$2"
  local env_file="${BUILD_ENV_DIR}/${env_name}.env"
  local example_file="${BUILD_ENV_DIR}/${env_name}.env.example"

  if [[ ! -f "${env_file}" ]]; then
    fail "profile file not found: ${env_file}. Copy ${example_file} to ${env_file} and fill in real values."
  fi

  local key value
  while IFS='=' read -r key value; do
    printf -v "${prefix}${key}" '%s' "${value}"
  done < <(
    set -a
    # shellcheck disable=SC1090
    source "${env_file}"
    set +a
    for key in "${PROFILE_KEYS[@]}"; do
      printf '%s=%s\n' "${key}" "${!key:-}"
    done
  )
}

load_build_profiles() {
  load_profile_prefixed prod PROD_
  load_profile_prefixed test TEST_
}

validate_profiles() {
  local spec env prefix key var
  for spec in "prod:PROD_" "test:TEST_"; do
    env="${spec%%:*}"
    prefix="${spec#*:}"
    for key in "${PROFILE_KEYS[@]}"; do
      var="${prefix}${key}"
      if [[ -z "${!var:-}" ]]; then
        fail "${key} must be set in ${BUILD_ENV_DIR}/${env}.env"
      fi
    done
  done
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

resolve_dvagentd_binary() {
  if [[ -f "${ROOT_DIR}/bin/dvagentd" ]]; then
    printf '%s\n' "${ROOT_DIR}/bin/dvagentd"
    return 0
  fi
  if [[ -f "${BUILD_DIR}/dvagentd" ]]; then
    printf '%s\n' "${BUILD_DIR}/dvagentd"
    return 0
  fi
  fail "dvagentd binary not found in ${ROOT_DIR}/bin or ${BUILD_DIR}"
}

# 可视化网关。它是可选组件：未构建时打包照常进行，只是不含 WebUI，
# 避免既有的纯 CLI 发布流程被新特性卡住。
resolve_dvwebd_binary() {
  if [[ -f "${ROOT_DIR}/bin/dvwebd" ]]; then
    printf '%s\n' "${ROOT_DIR}/bin/dvwebd"
    return 0
  fi
  if [[ -f "${BUILD_DIR}/dvwebd" ]]; then
    printf '%s\n' "${BUILD_DIR}/dvwebd"
    return 0
  fi
  printf '%s\n' ""
}

init_paths() {
  DEB_FINAL="${DIST_DIR}/${PKG_NAME}_${VERSION}_${ARCH}.deb"
  DISPLAY_DEB_FINAL="./dist/${PKG_NAME}_${VERSION}_${ARCH}.deb"
  OBFUSCATION_MAP_PATH="${DIST_DIR}/trammel-obfuscation_${VERSION}_${ARCH}.json"
}

cleanup_dist_outputs() {
  shopt -s nullglob
  local path
  for path in \
    "${DIST_DIR}/${PKG_NAME}.deb" \
    "${DIST_DIR}/${PKG_NAME}"_*.deb \
    "${DIST_DIR}/${PKG_NAME}"_*_"${ARCH}" \
    "${DIST_DIR}/trammel-obfuscation_"*_"${ARCH}".json; do
    rm -rf "${path}"
  done
  shopt -u nullglob
}

prepare_stage_tree() {
  cleanup_stage_dir
  STAGE_DIR="$(mktemp -d "${ROOT_DIR}/.pkg-staging.${PKG_NAME}.XXXXXX")"
  STAGED_DV_PATH="${STAGE_DIR}${APP_DIR}/bin/dv"
  STAGED_DVAGENT_PATH="${STAGE_DIR}${APP_DIR}/bin/dvagentd"
  STAGED_WRAPPER_PATH="${STAGE_DIR}/usr/bin/dv"
  DKMS_STAGE_SOURCE_DIR="${STAGE_DIR}${DKMS_SOURCE_DIR}"
  HELPER_STAGE_DIR="${STAGE_DIR}${HELPER_DIR}"

  mkdir -p "${STAGE_DIR}/DEBIAN"
  mkdir -p "${STAGE_DIR}${APP_DIR}/bin"
  mkdir -p "${STAGE_DIR}${APP_DIR}/lib"
  mkdir -p "${STAGE_DIR}${APP_DIR}/include"
  mkdir -p "${STAGE_DIR}/usr/bin"
  mkdir -p "${DKMS_STAGE_SOURCE_DIR}"
  mkdir -p "${HELPER_STAGE_DIR}"
}

copy_runtime_tree_if_exists() {
  local source_dir="$1"
  local dest_dir="$2"

  if [[ -d "${source_dir}" ]]; then
    cp -a "${source_dir}/." "${dest_dir}/"
  fi
}

stage_cli_payload() {
  local dv_bin_source="$1"
  local dvagent_bin_source="${2:-}"

  install -m 0755 "${dv_bin_source}" "${STAGED_DV_PATH}"
  if [[ -n "${dvagent_bin_source}" ]]; then
    install -m 0755 "${dvagent_bin_source}" "${STAGED_DVAGENT_PATH}"
  fi

  copy_runtime_tree_if_exists "${ROOT_DIR}/lib" "${STAGE_DIR}${APP_DIR}/lib"
  copy_runtime_tree_if_exists "${ROOT_DIR}/include" "${STAGE_DIR}${APP_DIR}/include"
  copy_runtime_tree_if_exists "/usr/local/include" "${STAGE_DIR}${APP_DIR}/include"

  shopt -s nullglob
  local f
  for f in \
    /usr/local/lib/libycrypto*.so* \
    /usr/local/lib/libcrypto_stdeth.so* \
    /usr/local/lib/libterminus.so* \
    /usr/local/lib/libbinary_reader.so* \
    /usr/local/lib/libsecp256k1.so*; do
    install -m 0644 "${f}" "${STAGE_DIR}${APP_DIR}/lib/$(basename "${f}")"
  done
  shopt -u nullglob
}

collect_deps() {
  local file="$1"
  # Resolve deps via the binary's own RUNPATH (e.g. /root/installed/lib), NOT the
  # caller's LD_LIBRARY_PATH. An interactive shell that has sourced the runtime env
  # carries LD_LIBRARY_PATH=/opt/datasafebox-cmd-cli/lib, which overrides RUNPATH and
  # would make ldd resolve libdscc_* to the *already-installed* (possibly stale) copy
  # under /opt — re-bundling the old lib into the new package and reintroducing the
  # very crash we just rebuilt to fix. Strip it so packaging is self-consistent.
  env -u LD_LIBRARY_PATH ldd "${file}" 2>/dev/null | awk '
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

stage_runtime_dependencies() {
  declare -A seen=()
  # Seed with both binaries so the daemon's extra runtime libs (CoreLib, gRPC,
  # protobuf, libnl) are bundled alongside the thin client's.
  local queue=("${STAGED_DV_PATH}")
  if [[ -f "${STAGED_DVAGENT_PATH}" ]]; then
    queue+=("${STAGED_DVAGENT_PATH}")
  fi
  local current dep base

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
}

write_cli_wrapper() {
  cat > "${STAGED_WRAPPER_PATH}" <<'EOF'
#!/bin/sh
APP_ROOT="/opt/datasafebox-cmd-cli"
export LD_LIBRARY_PATH="${APP_ROOT}/lib${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"
exec "${APP_ROOT}/bin/dv" "$@"
EOF
  chmod 0755 "${STAGED_WRAPPER_PATH}"
}

install_systemd_unit() {
  local unit_source="${ROOT_DIR}/packaging/dvagent.service"
  if [[ ! -f "${unit_source}" ]]; then
    fail "missing systemd unit: ${unit_source}"
  fi
  mkdir -p "${STAGE_DIR}/lib/systemd/system"
  install -m 0644 "${unit_source}" "${STAGE_DIR}/lib/systemd/system/dvagent.service"

  # 可视化网关的单元只在实际打包了 dvwebd 时安装，否则会留下一个必然启动失败的服务。
  if [[ -n "${DVWEBD_BIN_SOURCE:-}" ]]; then
    local web_unit="${ROOT_DIR}/packaging/dvweb.service"
    if [[ ! -f "${web_unit}" ]]; then
      fail "missing systemd unit: ${web_unit}"
    fi
    install -m 0644 "${web_unit}" "${STAGE_DIR}/lib/systemd/system/dvweb.service"
  fi
}

# 网关二进制 + 前端构建产物。前端产物缺失时视为未启用 WebUI：宁可不装，
# 也不要装一个只有后端、打开是空白页的服务。
stage_webui_payload() {
  if [[ -z "${DVWEBD_BIN_SOURCE:-}" ]]; then
    echo "  (skip) dvwebd 未构建，跳过 WebUI 打包"
    return 0
  fi
  local web_dist="${ROOT_DIR}/webui/dist"
  if [[ ! -f "${web_dist}/index.html" ]]; then
    fail "dvwebd 已构建但缺少前端产物 ${web_dist}/index.html；请先在 webui/ 执行 npm ci && npm run build"
  fi
  install -m 0755 "${DVWEBD_BIN_SOURCE}" "${STAGE_DIR}${APP_DIR}/bin/dvwebd"
  mkdir -p "${STAGE_DIR}${APP_DIR}/web"
  cp -a "${web_dist}/." "${STAGE_DIR}${APP_DIR}/web/"
  find "${STAGE_DIR}${APP_DIR}/web" -type f -exec chmod 0644 {} +
  find "${STAGE_DIR}${APP_DIR}/web" -type d -exec chmod 0755 {} +
}

render_dkms_conf() {
  if [[ ! -f "${TRAMMEL_DIR}/dkms.conf.in" ]]; then
    fail "missing DKMS template: ${TRAMMEL_DIR}/dkms.conf.in"
  fi
  sed "s/@MODULE_VERSION@/${VERSION}/g" "${TRAMMEL_DIR}/dkms.conf.in" \
    > "${DKMS_STAGE_SOURCE_DIR}/dkms.conf"
  chmod 0644 "${DKMS_STAGE_SOURCE_DIR}/dkms.conf"
}

copy_trammel_sources() {
  if [[ ! -d "${TRAMMEL_DIR}" ]]; then
    fail "trammel kernel module directory not found: ${TRAMMEL_DIR}"
  fi

  local path rel target_dir source_path mode
  while IFS= read -r -d '' path; do
    rel="${path#./}"
    source_path="${TRAMMEL_DIR}/${rel}"
    target_dir="${DKMS_STAGE_SOURCE_DIR}/$(dirname "${rel}")"
    mkdir -p "${target_dir}"

    if [[ "${rel}" == "dkms.conf.in" ]]; then
      continue
    fi

    mode="0644"
    if [[ "${rel}" == *.sh ]]; then
      mode="0755"
    fi

    install -m "${mode}" "${source_path}" "${target_dir}/$(basename "${rel}")"
  done < <(
    cd "${TRAMMEL_DIR}" && find . \
      \( -path './test' -o -path './.git' \) -prune -o \
      -name '*.mod.c' -prune -o \
      -type f \
      \( -name '*.c' -o -name '*.h' -o -name 'Makefile' -o -name 'dkms.conf.in' -o -name 'dkms-make.sh' \) \
      -print0
  )

  render_dkms_conf
}

obfuscate_trammel_sources() {
  if [[ "${TRAMMEL_OBFUSCATE}" == "0" ]]; then
    return 0
  fi

  if [[ ! -f "${OBFUSCATE_SCRIPT}" ]]; then
    fail "missing trammel obfuscation script: ${OBFUSCATE_SCRIPT}"
  fi

  local cmd=(python3 "${OBFUSCATE_SCRIPT}" \
    --src-dir "${DKMS_STAGE_SOURCE_DIR}" \
    --map-path "${OBFUSCATION_MAP_PATH}" \
    --output-file trammel.c)
  local source_name
  for source_name in "${TRAMMEL_BUNDLE_SOURCES[@]}"; do
    cmd+=(--bundle-source "${source_name}")
  done
  local header_name
  for header_name in "${TRAMMEL_FLATTEN_HEADERS[@]}"; do
    cmd+=(--flatten-header "${header_name}")
  done

  "${cmd[@]}"
}

write_bundled_trammel_makefile() {
  local makefile_path="${DKMS_STAGE_SOURCE_DIR}/Makefile"

  cat > "${makefile_path}" <<'EOF'
KDIR ?= /lib/modules/$(shell uname -r)/build

ifneq ($(strip $(DVAGENT_HASH_OVERRIDE)),)
    EXTRA_CFLAGS += -DFT_DVAGENT_HASH_OVERRIDE='"$(DVAGENT_HASH_OVERRIDE)"'
endif

obj-m = trammel.o

.PHONY: all module test test-clean load unload clean

all: module test

module:
	@if [ ! -d "$(KDIR)" ]; then \
		echo "ERROR: kernel build directory not found: $(KDIR)"; \
		echo "Install matching kernel headers first."; \
		exit 1; \
	fi
	$(MAKE) -C $(KDIR) M=$(CURDIR) EXTRA_CFLAGS="$(EXTRA_CFLAGS)" modules

test:
	@if [ -d test ]; then \
		$(MAKE) -C test; \
	fi

test-clean:
	@if [ -d test ]; then \
		$(MAKE) -C test clean; \
	fi

load: module
	@insmod ./trammel.ko || exit $$?
	@if [ ! -e /dev/trammel ]; then \
		echo "ERROR: /dev/trammel was not created automatically."; \
		echo "Ensure devtmpfs/udev is enabled (e.g. CONFIG_DEVTMPFS=y and /dev mounted as devtmpfs)."; \
		exit 1; \
	fi

unload:
	@rmmod trammel || exit $$?

clean:
	rm -rf .cache.mk .tmp_versions
	rm -f Module.symvers modules.order *.ko *.mod *.mod.c *.o *.symvers .*.cmd *.cmd
	@if [ -d "$(KDIR)" ]; then \
		$(MAKE) -C $(KDIR) M=$(CURDIR) clean; \
	fi
	@if [ -d test ]; then \
		$(MAKE) -C test clean; \
	fi
EOF

  chmod 0644 "${makefile_path}"
}

finalize_bundled_trammel_layout() {
  if [[ "${TRAMMEL_OBFUSCATE}" == "0" ]]; then
    return 0
  fi

  local -a staged_sources=() staged_headers=()
  local staged_path
  shopt -s nullglob
  staged_sources=("${DKMS_STAGE_SOURCE_DIR}"/*.c)
  staged_headers=("${DKMS_STAGE_SOURCE_DIR}"/*.h)
  shopt -u nullglob

  if [[ ! -f "${DKMS_STAGE_SOURCE_DIR}/trammel.c" ]]; then
    fail "missing flattened staged trammel source: ${DKMS_STAGE_SOURCE_DIR}/trammel.c"
  fi

  if [[ ${#staged_sources[@]} -ne 1 || "$(basename "${staged_sources[0]}")" != "trammel.c" ]]; then
    fail "expected exactly one staged .c file after flattening, found: ${staged_sources[*]}"
  fi

  if [[ ${#staged_headers[@]} -ne 0 ]]; then
    fail "expected no staged local header files after flattening, found: ${staged_headers[*]}"
  fi

  for staged_path in "${staged_sources[@]}"; do
    if grep -Eq '^#include[[:space:]]+"[^"]+"' "${staged_path}"; then
      fail "flattened staged trammel source still contains local includes: ${staged_path}"
    fi
  done

  write_bundled_trammel_makefile
}

write_control() {
  cat > "${STAGE_DIR}/DEBIAN/control" <<EOF
Package: ${PKG_NAME}
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Maintainer: DataSafeBox Team <support@datasafebox.local>
Depends: libc6, dkms, kmod, libcryptsetup12, e2fsprogs
Recommends: linux-headers-generic | linux-headers
Description: DataSafeBox command line tool with trammel DKMS payload
 This package installs the DataSafeBox CLI, bundles the runtime
 libraries required by dv, and ships the trammel DKMS sources under
 /usr/src/${MODULE_NAME}-${VERSION}.
EOF
  chmod 0644 "${STAGE_DIR}/DEBIAN/control"
}

write_manage_script() {
  local helper_path="${HELPER_STAGE_DIR}/manage.sh"

  cat > "${helper_path}" <<EOF
#!/bin/sh
set -eu

PKG_NAME='${PKG_NAME}'
MODULE_NAME='${MODULE_NAME}'
MODULE_VERSION='${VERSION}'
DKMS_SOURCE_DIR='${DKMS_SOURCE_DIR}'
AUTOLOAD_CONF='/etc/modules-load.d/datasafebox-trammel.conf'
LEGACY_AUTOLOAD_CONF='/etc/modules-load.d/${PKG_NAME}-trammel.conf'
CURRENT_KERNEL_RELEASE="\$(uname -r)"
CURRENT_EXTRA_MODULE_PATH="/lib/modules/\${CURRENT_KERNEL_RELEASE}/extra/\${MODULE_NAME}.ko"
MAKE_LOG_PATH="/var/lib/dkms/\${MODULE_NAME}/\${MODULE_VERSION}/build/make.log"

warn() {
  echo "WARNING: \$*" >&2
}

info() {
  echo "INFO: \$*" >&2
}

module_is_loaded() {
  lsmod | grep -q "^\${MODULE_NAME} "
}

# Route A never force-unloads the self-pinned module. This helper stages the
# freshly built module for autoload; it becomes active on the next reboot.
write_autoload_conf() {
  mkdir -p /etc/modules-load.d
  printf '%s\n' "\${MODULE_NAME}" > "\${AUTOLOAD_CONF}"
}

wait_for_device() {
  attempt=0
  while [ "\${attempt}" -lt 20 ]; do
    if [ -e "/dev/\${MODULE_NAME}" ]; then
      return 0
    fi
    sleep 0.1
    attempt=\$((attempt + 1))
  done
  return 1
}

cleanup_autoload_conf() {
  rm -f "\${AUTOLOAD_CONF}" "\${LEGACY_AUTOLOAD_CONF}"
}

cleanup_legacy_static_module() {
  if [ -f "\${CURRENT_EXTRA_MODULE_PATH}" ]; then
    rm -f "\${CURRENT_EXTRA_MODULE_PATH}"
    if ! depmod "\${CURRENT_KERNEL_RELEASE}"; then
      warn "depmod failed for \${CURRENT_KERNEL_RELEASE} after removing the legacy static module."
    fi
  fi
}

show_retry_hint() {
  warn "Install matching headers with: sudo apt install linux-headers-\$(uname -r)"
  warn "Retry module setup with: sudo dpkg-reconfigure \${PKG_NAME}"
  if [ -e "\${MAKE_LOG_PATH}" ]; then
    warn "DKMS build log: \${MAKE_LOG_PATH}"
  fi
}

ensure_dkms_added() {
  if ! dkms status -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" 2>/dev/null | grep -q "^\${MODULE_NAME}, \${MODULE_VERSION},"; then
    dkms add -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" >/dev/null
  fi
}

install_current_kernel() {
  if ! command -v dkms >/dev/null 2>&1; then
    warn "dkms is not available on this system."
    show_retry_hint
    return 0
  fi

  if [ ! -d "\${DKMS_SOURCE_DIR}" ]; then
    warn "DKMS source tree is missing: \${DKMS_SOURCE_DIR}"
    return 0
  fi

  if ! ensure_dkms_added; then
    warn "failed to register \${MODULE_NAME} with DKMS."
    show_retry_hint
    return 0
  fi

  if ! dkms install -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" -k "\${CURRENT_KERNEL_RELEASE}" --force; then
    warn "failed to build or install \${MODULE_NAME} for kernel \${CURRENT_KERNEL_RELEASE}."
    show_retry_hint
    return 0
  fi

  # Drop any stale statically-installed module so the DKMS build wins on reboot.
  cleanup_legacy_static_module

  if module_is_loaded; then
    # Route A: a previous trammel module is still resident and self-pinned. We
    # never force-unload it, so the freshly built module is staged on disk and
    # becomes active only after the next reboot. A resident module can never be
    # replaced in place, so we always ask for a reboot when one is loaded.
    write_autoload_conf
    info "\${MODULE_NAME} \${MODULE_VERSION} built for \${CURRENT_KERNEL_RELEASE}, but a previous \${MODULE_NAME} module is still loaded."
    info "REBOOT REQUIRED: the running module cannot be replaced in place; reboot to activate the new \${MODULE_NAME}."
    info "Until then 'dv' talks to the old module; its privileged kernel operations may be rejected (DVAgent hash mismatch)."
    return 0
  fi

  # Fresh install (or first boot after activation): safe to load now.
  if ! modprobe "\${MODULE_NAME}"; then
    warn "failed to load \${MODULE_NAME} after DKMS installation."
    warn "Secure Boot is not handled automatically by this package."
    show_retry_hint
    return 0
  fi

  if ! wait_for_device; then
    warn "/dev/\${MODULE_NAME} was not created after loading the module."
    show_retry_hint
    return 0
  fi

  write_autoload_conf
  info "\${MODULE_NAME} is installed for \${CURRENT_KERNEL_RELEASE} and /dev/\${MODULE_NAME} is ready."
}

remove_all() {
  cleanup_autoload_conf

  if command -v dkms >/dev/null 2>&1; then
    dkms remove -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" --all >/dev/null 2>&1 || true
  fi

  cleanup_legacy_static_module

  if module_is_loaded; then
    # Route A: the resident module is self-pinned and cannot be force-unloaded.
    # Disk state is cleaned so it will not reload after the next reboot.
    info "\${MODULE_NAME} is still loaded and self-protected; it will not be reloaded after the next reboot."
    info "To unload it immediately, authorize removal with 'dv __sys release' and then 'rmmod \${MODULE_NAME}'."
  fi
}

case "\${1:-}" in
  install)
    install_current_kernel
    ;;
  remove)
    remove_all
    ;;
  *)
    echo "Usage: \$(basename "\$0") <install|remove>" >&2
    exit 2
    ;;
esac
EOF

  chmod 0755 "${helper_path}"
}

write_postinst() {
  cat > "${STAGE_DIR}/DEBIAN/postinst" <<EOF
#!/bin/sh
set -e

HELPER='${HELPER_DIR}/manage.sh'

case "\${1:-}" in
  configure|reconfigure)
    if [ -x "\${HELPER}" ]; then
      "\${HELPER}" install || true
    else
      echo "WARNING: missing DKMS helper script: \${HELPER}" >&2
    fi
    # Enable and (re)start the resident DVAgent daemon. It is the kernel-allowed
    # DVAgent and must be running for the dv client and instance monitoring.
    # WebUI 网关以非 root 运行，需要 dvweb 用户/组：dvagentd 启动时若发现该组存在，
    # 会把套接字授予 root:dvweb 0660，网关才连得上。**必须先于 dvagentd 重启创建**，
    # 否则守护进程建 socket 时组尚不存在，会退回 0600，网关一直连接被拒。
    if [ -x '${APP_DIR}/bin/dvwebd' ]; then
      if ! getent group dvweb >/dev/null 2>&1; then
        groupadd --system dvweb || true
      fi
      if ! id dvweb >/dev/null 2>&1; then
        useradd --system --gid dvweb --home-dir /var/lib/dvweb --create-home \
                --shell /usr/sbin/nologin dvweb || true
      fi
      mkdir -p /var/lib/dvweb
      chown dvweb:dvweb /var/lib/dvweb
      chmod 0750 /var/lib/dvweb
    fi

    if command -v systemctl >/dev/null 2>&1; then
      systemctl daemon-reload || true
      systemctl enable dvagent.service || true
      systemctl restart dvagent.service || true
      # 网关依赖 dvagent，放在其后启动。
      if [ -x '${APP_DIR}/bin/dvwebd' ]; then
        systemctl enable dvweb.service || true
        systemctl restart dvweb.service || true
      fi
    fi
    ;;
esac
EOF
  chmod 0755 "${STAGE_DIR}/DEBIAN/postinst"
}

write_prerm() {
  cat > "${STAGE_DIR}/DEBIAN/prerm" <<EOF
#!/bin/sh
set -eu

MODULE_NAME='${MODULE_NAME}'
MODULE_VERSION='${VERSION}'
AUTOLOAD_CONF='/etc/modules-load.d/datasafebox-trammel.conf'
LEGACY_AUTOLOAD_CONF='/etc/modules-load.d/${PKG_NAME}-trammel.conf'
CURRENT_KERNEL_RELEASE="\$(uname -r)"
CURRENT_EXTRA_MODULE_PATH="/lib/modules/\${CURRENT_KERNEL_RELEASE}/extra/\${MODULE_NAME}.ko"

warn() {
  echo "WARNING: \$*" >&2
}

info() {
  echo "INFO: \$*" >&2
}

module_is_loaded() {
  lsmod | grep -q "^\${MODULE_NAME} "
}

cleanup_autoload_conf() {
  rm -f "\${AUTOLOAD_CONF}" "\${LEGACY_AUTOLOAD_CONF}"
}

remove_legacy_static_module() {
  if [ -f "\${CURRENT_EXTRA_MODULE_PATH}" ]; then
    rm -f "\${CURRENT_EXTRA_MODULE_PATH}"
    if ! depmod "\${CURRENT_KERNEL_RELEASE}"; then
      warn "depmod failed for \${CURRENT_KERNEL_RELEASE} after removing the legacy static module."
    fi
  fi
}

dkms_remove_this_version() {
  if command -v dkms >/dev/null 2>&1; then
    dkms remove -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" --all >/dev/null 2>&1 || true
  fi
}

# Route A: never force-unload the self-pinned trammel module. On upgrade we only
# clear the old DKMS registration so postinst can build/install the new version;
# the resident module keeps protecting the system until the next reboot, when
# the freshly built module is loaded instead. On removal we additionally drop
# the autoload entry so nothing reloads after the reboot.
warn_resident_module() {
  if module_is_loaded; then
    info "\${MODULE_NAME} is loaded and self-protected; it is left running and is never force-unloaded."
    info "REBOOT REQUIRED to complete activation/removal of \${MODULE_NAME}."
  fi
}

stop_dvagent_service() {
  # Stop the resident daemon before swapping binaries / removing. Never fails the
  # prerm (Route A: the kernel module itself is left resident until reboot).
  if command -v systemctl >/dev/null 2>&1; then
    # 网关先于守护进程停止：它是 dvagentd 的客户端，反序会在停机窗口内刷一批
    # "守护进程不可达"的失败请求。
    systemctl stop dvweb.service || true
    systemctl stop dvagent.service || true
    case "\${1:-}" in
      remove)
        systemctl disable dvweb.service || true
        systemctl disable dvagent.service || true
        ;;
    esac
  fi
}

case "\${1:-}" in
  upgrade|deconfigure)
    stop_dvagent_service "\${1:-}"
    remove_legacy_static_module
    dkms_remove_this_version
    warn_resident_module
    ;;
  remove)
    stop_dvagent_service "\${1:-}"
    cleanup_autoload_conf
    remove_legacy_static_module
    dkms_remove_this_version
    warn_resident_module
    ;;
esac
EOF
  chmod 0755 "${STAGE_DIR}/DEBIAN/prerm"
}

write_postrm() {
  cat > "${STAGE_DIR}/DEBIAN/postrm" <<EOF
#!/bin/sh
set -e

MODULE_NAME='${MODULE_NAME}'
MODULE_VERSION='${VERSION}'
AUTOLOAD_CONF='/etc/modules-load.d/datasafebox-trammel.conf'
LEGACY_AUTOLOAD_CONF='/etc/modules-load.d/${PKG_NAME}-trammel.conf'
CURRENT_KERNEL_RELEASE="\$(uname -r)"
CURRENT_EXTRA_MODULE_PATH="/lib/modules/\${CURRENT_KERNEL_RELEASE}/extra/\${MODULE_NAME}.ko"

warn() {
  echo "WARNING: \$*" >&2
}

cleanup_legacy_static_module() {
  rm -f "\${AUTOLOAD_CONF}" "\${LEGACY_AUTOLOAD_CONF}"
  if [ -f "\${CURRENT_EXTRA_MODULE_PATH}" ]; then
    rm -f "\${CURRENT_EXTRA_MODULE_PATH}"
    if ! depmod "\${CURRENT_KERNEL_RELEASE}"; then
      warn "depmod failed for \${CURRENT_KERNEL_RELEASE} after removing the legacy static module."
    fi
  fi
}

case "\${1:-}" in
  remove|purge|upgrade|failed-upgrade|abort-install|abort-upgrade|disappear)
    cleanup_legacy_static_module
    if command -v dkms >/dev/null 2>&1; then
      dkms remove -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" --all >/dev/null 2>&1 || true
    fi
    ;;
esac
EOF
  chmod 0755 "${STAGE_DIR}/DEBIAN/postrm"
}

write_maintainer_files() {
  write_manage_script
  write_postinst
  write_prerm
  write_postrm
}

build_package() {
  dpkg-deb --build --root-owner-group "${STAGE_DIR}" "${DEB_FINAL}"
}

parse_args "$@"
load_build_profiles
validate_profiles

case "${TRAMMEL_OBFUSCATE}" in
  0|1)
    ;;
  *)
    fail "TRAMMEL_OBFUSCATE must be 0 or 1, got '${TRAMMEL_OBFUSCATE}'"
    ;;
esac

init_paths

# 组装两套环境的编译期定义：-DPROD_<KEY>=... -DTEST_<KEY>=...
CMAKE_PROFILE_ARGS=()
for prefix in PROD TEST; do
  for key in "${PROFILE_KEYS[@]}"; do
    var="${prefix}_${key}"
    CMAKE_PROFILE_ARGS+=("-D${var}=${!var}")
  done
done

# DSCC SDK 路径：优先 --dscc-dir / DSCC_DIR 环境变量；未提供则沿用 build 缓存。
if [[ -n "${DSCC_DIR}" ]]; then
  if [[ ! -d "${DSCC_DIR}" ]]; then
    fail "DSCC_DIR does not exist: ${DSCC_DIR}"
  fi
  CMAKE_PROFILE_ARGS+=("-DDSCC_DIR=${DSCC_DIR}")
fi

echo "Building single dual-environment package (test + prod)."
echo "[1/5] Configure + build dv"
cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" \
  -DCMAKE_BUILD_TYPE=Release \
  "${CMAKE_PROFILE_ARGS[@]}"
cmake --build "${BUILD_DIR}" -j"$(nproc)"

DV_BIN_SOURCE="$(resolve_dv_binary)"
DVAGENT_BIN_SOURCE="$(resolve_dvagentd_binary)"
DVWEBD_BIN_SOURCE="$(resolve_dvwebd_binary)"

echo "[2/5] Prepare staging tree"
mkdir -p "${DIST_DIR}"
cleanup_dist_outputs
prepare_stage_tree

echo "[3/5] Stage CLI, daemon and DKMS payloads"
stage_cli_payload "${DV_BIN_SOURCE}" "${DVAGENT_BIN_SOURCE}"
stage_webui_payload
stage_runtime_dependencies
write_cli_wrapper
install_systemd_unit
copy_trammel_sources
obfuscate_trammel_sources
finalize_bundled_trammel_layout

echo "[4/5] Write package metadata"
write_control
write_maintainer_files

echo "[5/5] Build deb package"
build_package

echo
echo "Done."
echo "Deb package:"
echo "  ${DEB_FINAL}"
if [[ "${TRAMMEL_OBFUSCATE}" == "1" ]]; then
  echo "Obfuscation map:"
  echo "  ${OBFUSCATION_MAP_PATH}"
fi
echo
echo "Install with:"
echo "  sudo dpkg -i ${DISPLAY_DEB_FINAL} || sudo apt-get install -f -y"
