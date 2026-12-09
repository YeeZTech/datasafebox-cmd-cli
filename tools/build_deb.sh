#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=lib/pkg_stage.sh
source "${ROOT_DIR}/tools/lib/pkg_stage.sh"

ARCH="${ARCH:-$(dpkg --print-architecture)}"
SYSTEMD_UNIT_DIR="/lib/systemd/system"
MANAGE_HEADERS_HINT='sudo apt install linux-headers-$(uname -r)'
MANAGE_RETRY_HINT="sudo ${HELPER_DIR}/manage.sh install"

DEB_FINAL=""
DISPLAY_DEB_FINAL=""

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

write_control() {
  mkdir -p "${STAGE_DIR}/DEBIAN"
  cat > "${STAGE_DIR}/DEBIAN/control" <<EOF
Package: ${PKG_NAME}
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Maintainer: DataSafeBox Team <support@datasafebox.local>
Depends: libc6, libgcc-s1, libstdc++6, dkms, kmod, libcryptsetup12, e2fsprogs
Recommends: linux-headers-generic | linux-headers
Description: DataSafeBox command line tool with trammel DKMS payload
 This package installs the DataSafeBox CLI, bundles the runtime
 libraries required by dv, and ships the trammel DKMS sources under
 /usr/src/${MODULE_NAME}-${VERSION}.
EOF
  chmod 0644 "${STAGE_DIR}/DEBIAN/control"
}

write_postinst() {
  cat > "${STAGE_DIR}/DEBIAN/postinst" <<EOF
#!/bin/sh
set -e

HELPER='${HELPER_DIR}/manage.sh'

case "\${1:-}" in
  configure|reconfigure)
    # A kernel module that cannot be built or loaded fails the install - after
    # the rest of the setup below, so dvagentd still comes up and says why it
    # refuses safe-domain operations.
    helper_status=0
    if [ -x "\${HELPER}" ]; then
      "\${HELPER}" install || helper_status=\$?
    else
      echo "ERROR: missing DKMS helper script: \${HELPER}" >&2
      helper_status=1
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
      # 清掉上一次失败留下的限流状态：服务若在 StartLimitIntervalSec(300s) 内已连败
      # StartLimitBurst 次，下面的 restart 会被 systemd 直接拒绝（start-limit-hit），
      # 用户装包失败后立即重装就会撞上。
      systemctl reset-failed dvagent.service dvweb.service >/dev/null 2>&1 || true
      systemctl enable dvagent.service || true
      systemctl restart dvagent.service || true
      # 网关依赖 dvagent，放在其后启动。dvagent 是 Type=simple，restart 返回时它未必
      # 已在监听（要先恢复运行中的实例）；dvwebd 启动时会自己等它就绪。
      if [ -x '${APP_DIR}/bin/dvwebd' ]; then
        systemctl enable dvweb.service || true
        systemctl restart dvweb.service || true
      fi
    fi

    if [ "\${helper_status}" -ne 0 ]; then
      echo "ERROR: the trammel kernel module could not be built or loaded for the running kernel." >&2
      echo "ERROR: safe-domain operations (instances, whitelists, import/export) are refused until it is." >&2
      echo "ERROR: fix the cause reported above (usually missing kernel headers), then run: sudo dpkg --configure -a" >&2
      exit 1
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

# DKMS also uses extra/: never infer static-file ownership from this path.
warn_retained_module_path() {
  if [ -e "\${CURRENT_EXTRA_MODULE_PATH}" ] || [ -L "\${CURRENT_EXTRA_MODULE_PATH}" ]; then
    warn "leaving \${CURRENT_EXTRA_MODULE_PATH} to DKMS; file ownership cannot be determined from this path."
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
# the package autoload entry; files of unknown ownership are retained.
warn_resident_module() {
  if module_is_loaded; then
    info "\${MODULE_NAME} is loaded and self-protected; it is left running and is never force-unloaded."
    info "Reboot is required to end this resident module; check retained module files before reboot."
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
    dkms_remove_this_version
    warn_retained_module_path
    warn_resident_module
    ;;
  remove)
    stop_dvagent_service "\${1:-}"
    cleanup_autoload_conf
    dkms_remove_this_version
    warn_retained_module_path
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

# DKMS also uses extra/: never infer static-file ownership from this path.
warn_retained_module_path() {
  if [ -e "\${CURRENT_EXTRA_MODULE_PATH}" ] || [ -L "\${CURRENT_EXTRA_MODULE_PATH}" ]; then
    warn "leaving \${CURRENT_EXTRA_MODULE_PATH} to DKMS; file ownership cannot be determined from this path."
  fi
}

case "\${1:-}" in
  remove|purge|upgrade|failed-upgrade|abort-install|abort-upgrade|disappear)
    if command -v dkms >/dev/null 2>&1; then
      dkms remove -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" --all >/dev/null 2>&1 || true
    fi
    warn_retained_module_path
    ;;
esac

# The autoload entry ("load trammel at boot") belongs to the installed package,
# not to one version of it. dpkg runs this old postrm in the middle of an
# upgrade, after the new files are unpacked and before the new postinst; the
# entry deleted here used to be rewritten only if the new build succeeded, so
# a failed build left a machine that booted without trammel.
case "\${1:-}" in
  remove|purge|abort-install|disappear)
    rm -f "\${AUTOLOAD_CONF}" "\${LEGACY_AUTOLOAD_CONF}"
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
configure_and_build_cli
# 必须早于 stage_cli_payload：进包的是 strip 之后的二进制，.debug 只留在
# dist/debug/ 供 CI 上传给 Sentry。
split_debug_symbols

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
rewrite_staged_elf_rpaths "${STAGE_DIR}"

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
