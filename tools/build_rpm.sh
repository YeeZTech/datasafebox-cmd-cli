#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
# shellcheck source=lib/pkg_stage.sh
source "${ROOT_DIR}/tools/lib/pkg_stage.sh"

# EL9 系（CentOS Stream 9 / Rocky Linux 9 / RHEL9 / AlmaLinux 9）专用产物。
# 不覆盖 EL8：EL8 官方仓库 + EPEL8 都没有 grpc-devel/grpc-plugins，构建本项目
# 需要的完整 gRPC 开发包只有 EPEL9 才提供。
ARCH="${ARCH:-$(uname -m)}"
SYSTEMD_UNIT_DIR="/usr/lib/systemd/system"
RPM_RELEASE="${RPM_RELEASE:-1}"
MANAGE_HEADERS_HINT='sudo dnf install kernel-devel-$(uname -r)'
MANAGE_RETRY_HINT="sudo ${HELPER_DIR}/manage.sh install"

RPM_TOPDIR=""
RPM_FINAL=""
DISPLAY_RPM_FINAL=""

cleanup_rpm_topdir() {
  if [[ -n "${RPM_TOPDIR}" && -d "${RPM_TOPDIR}" ]]; then
    rm -rf "${RPM_TOPDIR}"
  fi
}

trap 'cleanup_stage_dir; cleanup_rpm_topdir' EXIT

usage() {
  cat <<EOF
Usage: $(basename "$0") [--dscc-dir DIR] [--trammel-dir DIR]

Build a single ${PKG_NAME} rpm package (EL9: CentOS Stream 9 / Rocky Linux 9 /
RHEL9 / AlmaLinux 9) that bundles BOTH the test and prod environment
profiles. The runtime environment is selected by the user via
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

Target machines need EPEL enabled (\`dnf install epel-release\`) to satisfy
the \`dkms\` runtime dependency; EL9 does not ship it in the base repos.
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
  OBFUSCATION_MAP_PATH="${DIST_DIR}/trammel-obfuscation_${VERSION}_${ARCH}.json"
}

cleanup_dist_outputs() {
  shopt -s nullglob
  local path
  for path in \
    "${DIST_DIR}/${PKG_NAME}"-*."${ARCH}".rpm \
    "${DIST_DIR}/trammel-obfuscation_"*_"${ARCH}".json; do
    rm -rf "${path}"
  done
  shopt -u nullglob
}

# %files 只需列出本包私有的几个子树/文件：/opt/... 和 /usr/src/trammel-<ver>
# 整体递归拥有（其下所有内容已由 stage_cli_payload/stage_webui_payload/
# copy_trammel_sources 放好），不单独声明 /opt、/usr/lib 等公共目录的所有权，
# 避免和 filesystem 包产生"文件属于两个包"的告警。
write_spec() {
  local spec_path="$1"

  cat > "${spec_path}" <<EOF
Name: ${PKG_NAME}
Version: ${VERSION}
Release: ${RPM_RELEASE}%{?dist}
Summary: DataSafeBox command line tool with trammel DKMS payload
License: Proprietary
BuildArch: ${ARCH}
# 关掉 rpmbuild 对 payload 里 ELF 文件的自动依赖扫描。/opt/${PKG_NAME}/lib 下
# 捆绑了一整套私有运行时库（Qt5/gRPC/protobuf/OpenSSL 1.1/DSCC SDK 等，很多
# 版本比 EL9 官方仓库新/旧不一致，且本来就不指望仓库提供——这正是"捆绑"的意义），
# 默认的 find-requires 会把这些库的 soname 一个个扫出来写进 Requires，导致
# dnf install 在目标机上因为解不开这些假依赖而失败。deb 那边从来没有这个问题，
# 是因为 dpkg-deb 本身不做这种自动扫描，Depends 完全靠手写；这里显式关掉，
# 依赖仅由下面手写的 Requires 声明。
AutoReqProv: no

Requires: glibc, libgcc, libstdc++, dkms, kmod, cryptsetup-libs, e2fsprogs
Recommends: kernel-devel
Requires(post): systemd
Requires(preun): systemd
Requires(postun): systemd

%description
This package installs the DataSafeBox CLI, bundles the runtime
libraries required by dv, and ships the trammel DKMS sources under
/usr/src/${MODULE_NAME}-${VERSION}.

Target machines need EPEL enabled (dnf install epel-release) to satisfy
the dkms dependency; EL9 does not ship it in the base repos.

%install
# rpm 在执行本节点之前，无论这里写不写内容，都会自动先清空并重建
# %{buildroot}（这是 rpmbuild 的固定前置动作，不是本 spec 触发的）。之前把
# --buildroot 直接指向调用方已经填好内容的 staging 目录、这里留空，就会导致
# 那个自动清空动作把 staging 目录的内容全删掉，下面 files 小节列的路径自然
# 全部报 "File not found"。所以这里让 staging 目录只作为独立的源目录，由本
# 节点显式整棵拷进 rpm 真正管理的 %{buildroot}。
cp -a "${STAGE_DIR}/." "%{buildroot}/"

%files
${APP_DIR}
/usr/bin/dv
${HELPER_DIR}
${SYSTEMD_UNIT_DIR}/dvagent.service
EOF

  if [[ -n "${DVWEBD_BIN_SOURCE:-}" ]]; then
    echo "${SYSTEMD_UNIT_DIR}/dvweb.service" >> "${spec_path}"
  fi

  cat >> "${spec_path}" <<EOF
${DKMS_SOURCE_DIR}

%post
case "\$1" in
  1|2)
    # WebUI 网关以非 root 运行，需要 dvweb 用户/组：dvagentd 启动时若发现该组存在，
    # 会把套接字授予 root:dvweb 0660，网关才连得上。**必须先于 dvagentd 重启创建**，
    # 否则守护进程建 socket 时组尚不存在，会退回 0600，网关一直连接被拒。
    if [ -x '${APP_DIR}/bin/dvwebd' ]; then
      if ! getent group dvweb >/dev/null 2>&1; then
        groupadd --system dvweb || true
      fi
      if ! id dvweb >/dev/null 2>&1; then
        useradd --system --gid dvweb --home-dir /var/lib/dvweb --create-home \\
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
    ;;
esac

# 内核模块与服务放到整个事务的最后一步：rpm 先跑新包的 post、后跑旧包的
# preun/postun，旧包脚本里的 dkms remove 会删掉同一版本号（只升 release）
# 刚编好的模块，post 里装了也白装。posttrans 在旧包脚本之后执行。
# 模块编不出来或加载不了就报错退出，而不是装成功却没有模块。
%posttrans
HELPER='${HELPER_DIR}/manage.sh'
helper_status=0
if [ -x "\${HELPER}" ]; then
  "\${HELPER}" install || helper_status=\$?
else
  echo "ERROR: missing DKMS helper script: \${HELPER}" >&2
  helper_status=1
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

if [ "\${helper_status}" -ne 0 ]; then
  echo "ERROR: the trammel kernel module could not be built or loaded for the running kernel." >&2
  echo "ERROR: safe-domain operations (instances, whitelists, import/export) are refused until it is." >&2
  echo "ERROR: fix the cause reported above (usually missing kernel headers), then run: sudo \${HELPER} install" >&2
  exit 1
fi

%preun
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

# Route A：never force-unload the self-pinned trammel module. 常驻模块在
# 重启前始终受保护，这几个函数只负责磁盘上的 DKMS 注册/自动加载配置。
warn_resident_module() {
  if module_is_loaded; then
    info "\${MODULE_NAME} is loaded and self-protected; it is left running and is never force-unloaded."
    info "REBOOT REQUIRED to complete activation/removal of \${MODULE_NAME}."
  fi
}

stop_dvagent_service() {
  if command -v systemctl >/dev/null 2>&1; then
    # 网关先于守护进程停止：它是 dvagentd 的客户端，反序会在停机窗口内刷一批
    # "守护进程不可达"的失败请求。
    systemctl stop dvweb.service || true
    systemctl stop dvagent.service || true
    if [ "\$1" = "0" ]; then
      systemctl disable dvweb.service || true
      systemctl disable dvagent.service || true
    fi
  fi
}

# rpm preun 脚本的 \$1：0=彻底卸载，1=正被新版本升级替换。dpkg 是旧包 prerm 先跑、
# 新包 postinst 后跑；rpm 顺序相反——新包 post 先跑、旧包 preun/postun 后跑。
# 因此"只有彻底卸载才清 autoload conf"这条规则必须原样保留：升级场景如果清了
# 它，会把新包 post 刚写好的 autoload 配置冲掉。
# （注：这几行注释故意不写百分号前缀——spec 注释行里紧跟 section 名的百分号
# 写法会被 rpm 解析成真实 section 标记而不是注释，即使整行以 # 开头也一样，
# 会触发 second-section 解析错误；上面 install 一节的注释就因此炸过一次。）
case "\$1" in
  0)
    stop_dvagent_service "\$1"
    cleanup_autoload_conf
    remove_legacy_static_module
    dkms_remove_this_version
    warn_resident_module
    ;;
  1)
    stop_dvagent_service "\$1"
    remove_legacy_static_module
    warn_resident_module
    ;;
esac

%postun
MODULE_NAME='${MODULE_NAME}'
MODULE_VERSION='${VERSION}'
AUTOLOAD_CONF='/etc/modules-load.d/datasafebox-trammel.conf'
LEGACY_AUTOLOAD_CONF='/etc/modules-load.d/${PKG_NAME}-trammel.conf'
CURRENT_KERNEL_RELEASE="\$(uname -r)"
CURRENT_EXTRA_MODULE_PATH="/lib/modules/\${CURRENT_KERNEL_RELEASE}/extra/\${MODULE_NAME}.ko"

warn() {
  echo "WARNING: \$*" >&2
}

remove_legacy_static_module() {
  if [ -f "\${CURRENT_EXTRA_MODULE_PATH}" ]; then
    rm -f "\${CURRENT_EXTRA_MODULE_PATH}"
    if ! depmod "\${CURRENT_KERNEL_RELEASE}"; then
      warn "depmod failed for \${CURRENT_KERNEL_RELEASE} after removing the legacy static module."
    fi
  fi
}

remove_legacy_static_module
# 升级时（\$1=1），新包若带的是同一个模块版本（只升 release），这份 DKMS 源码
# 目录此刻仍归新包所有、依然存在：这时 dkms remove 删的是新包刚编好的模块，
# 必须跳过。版本不同时旧目录已随旧包文件删除，照常注销旧版本。
if command -v dkms >/dev/null 2>&1; then
  if [ "\$1" = "0" ] || [ ! -d "/usr/src/\${MODULE_NAME}-\${MODULE_VERSION}" ]; then
    dkms remove -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" --all >/dev/null 2>&1 || true
  fi
fi

# 同 preun 脚本：只有 \$1=0（彻底卸载）才清 autoload conf，\$1=1（升级）留给新包的
# post 脚本去维护，这里清了反而会冲掉新包刚写好的状态。
if [ "\$1" = "0" ]; then
  rm -f "\${AUTOLOAD_CONF}" "\${LEGACY_AUTOLOAD_CONF}"
fi
EOF
}

build_package() {
  local spec_path="${RPM_TOPDIR}/SPECS/${PKG_NAME}.spec"
  # 必须与 STAGE_DIR（write_spec 里 %install 的拷贝源）不同路径：rpmbuild 会
  # 在跑 %install 之前自动清空并重建 --buildroot 指向的目录，如果这里还是
  # STAGE_DIR，等于把刚拷进去的内容立刻删光。
  local buildroot_dir="${RPM_TOPDIR}/BUILDROOT/${PKG_NAME}-${VERSION}-${ARCH}"
  mkdir -p "${RPM_TOPDIR}"/{BUILD,BUILDROOT,RPMS,SRPMS,SPECS,SOURCES}
  write_spec "${spec_path}"

  rpmbuild -bb \
    --define "_topdir ${RPM_TOPDIR}" \
    --define "_build_id_links none" \
    --define "_unpackaged_files_terminate_build 1" \
    --define "debug_package %{nil}" \
    --define "__os_install_post %{nil}" \
    --buildroot "${buildroot_dir}" \
    --target "${ARCH}" \
    "${spec_path}"

  local built_rpm
  built_rpm="$(find "${RPM_TOPDIR}/RPMS" -name '*.rpm' -print -quit)"
  if [[ -z "${built_rpm}" ]]; then
    fail "rpmbuild reported success but no .rpm was found under ${RPM_TOPDIR}/RPMS"
  fi

  RPM_FINAL="${DIST_DIR}/$(basename "${built_rpm}")"
  DISPLAY_RPM_FINAL="./dist/$(basename "${built_rpm}")"
  install -m 0644 "${built_rpm}" "${RPM_FINAL}"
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
# dist/debug/ 供 CI 上传给 Sentry。rpm 侧的 debug_package/__os_install_post
# 仍然保持关闭——拆分与 strip 已经在这里做完，交给 rpm 再做一遍只会打架。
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
write_manage_script
copy_trammel_sources
obfuscate_trammel_sources
finalize_bundled_trammel_layout

echo "[4/5] Write package metadata"
RPM_TOPDIR="$(mktemp -d "${ROOT_DIR}/.pkg-rpmtop.${PKG_NAME}.XXXXXX")"

echo "[5/5] Build rpm package"
build_package

echo
echo "Done."
echo "RPM package:"
echo "  ${RPM_FINAL}"
if [[ "${TRAMMEL_OBFUSCATE}" == "1" ]]; then
  echo "Obfuscation map:"
  echo "  ${OBFUSCATION_MAP_PATH}"
fi
echo
echo "Install with:"
echo "  sudo dnf install ${DISPLAY_RPM_FINAL}"
echo "(target machine needs EPEL enabled first: sudo dnf install epel-release)"
