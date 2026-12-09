#!/usr/bin/env bash
# Shared staging library for tools/build_deb.sh and tools/build_rpm.sh.
#
# Everything here is packaging-format agnostic: cmake configure/build, binary
# and shared-library dependency collection, trammel DKMS source obfuscation
# and bundling, systemd unit / WebUI staging, and the manage.sh DKMS helper.
# Format-specific bits (control/spec metadata, postinst/prerm/postrm vs
# %post/%preun/%postun, final package assembly, ARCH resolution, artifact
# naming) intentionally stay in the calling script — see BUILD.md §8.
#
# Callers must set ROOT_DIR before sourcing this file.

if [[ -z "${ROOT_DIR:-}" ]]; then
  echo "ERROR: pkg_stage.sh requires ROOT_DIR to be set before sourcing" >&2
  exit 1
fi

PKG_NAME="datasafebox-cmd-cli"
MODULE_NAME="trammel"
APP_DIR="/opt/${PKG_NAME}"
TRAMMEL_DIR="${TRAMMEL_DIR:-${ROOT_DIR}/trammel_lkm}"
DSCC_DIR="${DSCC_DIR:-}"
PYTHON="${PYTHON:-python3}"
BUILD_ENV_DIR="${ROOT_DIR}/tools/build_env"
BUILD_DIR="${BUILD_DIR:-${ROOT_DIR}/build}"
VERSION="${VERSION:-$(sed -n 's/^project(dv VERSION \([0-9][0-9.]*\).*/\1/p' "${ROOT_DIR}/CMakeLists.txt" | head -n 1)}"
TRAMMEL_OBFUSCATE="${TRAMMEL_OBFUSCATE:-1}"
TRAMMEL_BUNDLE_SOURCES=(
  src/core/setup.c
  src/hooks/hook.c
  src/hooks/hook_util.c
  src/policy/syscall.c
  src/core/util.c
  src/hooks/fs.c
  src/hooks/exec.c
  src/hooks/pipe.c
  src/core/domain.c
  src/policy/whitelist.c
  src/policy/argv_whitelist.c
  src/hooks/net.c
  src/hooks/shm.c
  src/hooks/proc.c
  src/control/trammel_dev.c
  src/control/trammel_genl.c
  src/guards/raw_guard.c
  src/guards/directory.c
  src/guards/nfs_mount.c
)
TRAMMEL_FLATTEN_HEADERS=(
  include/config.h
  include/kernel_compat.h
  include/guards/nfs_mount.h
  include/common.h
  include/core/domain.h
  include/guards/directory.h
  include/err_code.h
  include/hooks/hook.h
  # hook_util.h 引用 trammel_genl.h，必须排在它之前。
  include/uapi/trammel_genl.h
  include/hooks/hook_util.h
  include/log.h
  include/hooks/pipe.h
  include/policy/syscall.h
  include/uapi/trammel_dev.h
  # argv_whitelist.h 引用 trammel_dev.h，而展平是按本列表顺序拼接的（脚本会
  # 校验被依赖者必须排在前面），所以它只能排在 trammel_dev.h 之后。
  include/policy/argv_whitelist.h
  include/core/util.h
  include/policy/whitelist.h
  include/guards/raw_guard.h
)

if [[ -z "${VERSION}" ]]; then
  VERSION="1.0.1"
fi

# 单个 dv 二进制内置 test/prod 两套端点配置，打包时同时注入两套（前缀 PROD_/TEST_）。
# 这些是 CLI CMake 实际消费的编译期配置；.env 中其余字段（maintenance/enable
# 开关等）当前 CLI 构建未使用，故不再传入 cmake。
# SENTRY_DSN 两个环境通常填同一个值——Sentry 侧是同一个 project，靠 environment
# 区分；留空即该环境不上报。
PROFILE_KEYS=(
  DOMAIN_MGR_SERVICE_URL
  DIANSHU_SSO_SERVICE_URL
  OPENBAO_SERVICE_URL
  CASDOOR_CLIENT_ID
  CASDOOR_REDIRECT_URI
  CASDOOR_STATE_URL
  TRANSFER_SIGNAL_URL
  SENTRY_DSN
)
# Keep the explicit plugin/dlopen roots shared with the RPM ABI audit.
VENDOR_RUNTIME_PATTERNS=(
  'libycrypto*.so*'
  'libcrypto_stdeth.so*'
  'libterminus.so*'
  'libbinary_reader.so*'
  'libsecp256k1.so*'
)
BUILD_ENV=""

DIST_DIR="${ROOT_DIR}/dist"
STAGE_DIR=""
OBFUSCATION_MAP_PATH=""

STAGED_DV_PATH=""
STAGED_DVAGENT_PATH=""
STAGED_DVWEBD_PATH=""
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

# 组装两套环境的编译期定义（-DPROD_<KEY>=... -DTEST_<KEY>=...）、配置并构建
# dv/dvagentd/dvwebd。两种打包格式的构建产物完全一致，只是后续打包方式不同。
configure_and_build_cli() {
  echo "Building single dual-environment package (test + prod)."
  echo "[1/5] Configure + build dv"

  local CMAKE_PROFILE_ARGS=() prefix key var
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

  # The source archive may not contain the trammel git submodule; compile against
  # the same external source tree that is later staged for DKMS.
  if [[ -n "${TRAMMEL_DIR}" ]]; then
    CMAKE_PROFILE_ARGS+=("-DTRAMMEL_INCLUDE_DIR=${TRAMMEL_DIR}")
  fi

  # RelWithDebInfo 而非 Release：Sentry 的 native 栈没有 DWARF 就只剩函数名，
  # 崩溃基本不可读。调试信息随后由 split_debug_symbols 拆出来单独归档，发行
  # 二进制仍然是 strip 过的，包体不会变大。
  cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" \
    -DCMAKE_BUILD_TYPE=RelWithDebInfo \
    "${CMAKE_PROFILE_ARGS[@]}"
  cmake --build "${BUILD_DIR}" -j"$(nproc)"

  DV_BIN_SOURCE="$(resolve_dv_binary)"
  DVAGENT_BIN_SOURCE="$(resolve_dvagentd_binary)"
  DVWEBD_BIN_SOURCE="$(resolve_dvwebd_binary)"
}

# 把调试信息从三个发行二进制里拆出来，放进 dist/debug/，然后 strip 掉原件。
#
# 必须在 stage 之前跑：staging 之后的拷贝进包，.debug 不进包（它们只上传给
# Sentry）。--add-gnu-debuglink 让本地 gdb 仍能顺着找回符号；Sentry 侧靠的是
# GNU build-id，与 debuglink 无关，两条路都留着。
split_debug_symbols() {
  echo "[1.5/5] Split debug symbols"
  if ! command -v objcopy >/dev/null 2>&1; then
    fail "objcopy not found (binutils); required to split debug symbols for Sentry upload"
  fi

  local debug_dir="${DIST_DIR}/debug"
  rm -rf "${debug_dir}"
  mkdir -p "${debug_dir}"

  local bin name
  for bin in "${DV_BIN_SOURCE}" "${DVAGENT_BIN_SOURCE}" "${DVWEBD_BIN_SOURCE}"; do
    [[ -f "${bin}" ]] || fail "binary not found while splitting debug symbols: ${bin}"
    name="$(basename "${bin}")"
    objcopy --only-keep-debug "${bin}" "${debug_dir}/${name}.debug" \
      || fail "objcopy --only-keep-debug failed for ${bin}"
    objcopy --strip-debug --add-gnu-debuglink="${debug_dir}/${name}.debug" "${bin}" \
      || fail "objcopy --strip-debug failed for ${bin}"
    echo "  ${name} -> ${debug_dir}/${name}.debug"
  done
}

prepare_stage_tree() {
  cleanup_stage_dir
  STAGE_DIR="$(mktemp -d "${ROOT_DIR}/.pkg-staging.${PKG_NAME}.XXXXXX")"
  STAGED_DV_PATH="${STAGE_DIR}${APP_DIR}/bin/dv"
  STAGED_DVAGENT_PATH="${STAGE_DIR}${APP_DIR}/bin/dvagentd"
  STAGED_DVWEBD_PATH="${STAGE_DIR}${APP_DIR}/bin/dvwebd"
  STAGED_WRAPPER_PATH="${STAGE_DIR}/usr/bin/dv"
  DKMS_STAGE_SOURCE_DIR="${STAGE_DIR}${DKMS_SOURCE_DIR}"
  HELPER_STAGE_DIR="${STAGE_DIR}${HELPER_DIR}"

  mkdir -p "${STAGE_DIR}${APP_DIR}/bin"
  mkdir -p "${STAGE_DIR}${APP_DIR}/lib"
  mkdir -p "${STAGE_DIR}${APP_DIR}/include"
  # 显式收紧为 0755，防止宽松 umask 留下 group/world 可写位，触发新版
  # trammel_lkm/dkms-make.sh 的 check_trusted_tree() 拒绝 dvagentd 路径。
  chmod 0755 "${STAGE_DIR}/opt" "${STAGE_DIR}${APP_DIR}" \
    "${STAGE_DIR}${APP_DIR}/bin" "${STAGE_DIR}${APP_DIR}/lib" \
    "${STAGE_DIR}${APP_DIR}/include"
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

# 构建机上可用于兜底解析依赖的目录，顺序即优先级。由 init_lib_search_dirs 填充。
DSCC_LIB_SEARCH_DIRS=()

# --dscc-dir/DSCC_DIR 未显式给出时 configure_and_build_cli 会沿用 build 缓存里的
# 值，这里必须读同一个值：兜底搜索若指向另一个 SDK 目录，捞到的就是与实际链接
# 对象无关（甚至版本不符）的库。
resolve_effective_dscc_dir() {
  if [[ -n "${DSCC_DIR}" ]]; then
    printf '%s\n' "${DSCC_DIR}"
    return 0
  fi
  local cache="${BUILD_DIR}/CMakeCache.txt"
  if [[ -f "${cache}" ]]; then
    sed -n 's/^DSCC_DIR:[A-Z]*=//p' "${cache}" | head -n 1
  fi
}

# DSCC SDK 的第三方运行时库有多种布局：源码检出是 third_party/linux/<pkg>/lib，
# 安装树/发布 zip 是 deps/<pkg>/lib，也可能将运行时闭包平铺在 deps/lib。都要覆盖——
# 历史上这里只写死了 /usr/local/lib，而 ycrypto 从来不装在那儿，glob 匹配为空又被
# nullglob 静默吞掉，于是 libycrypto_* 无声漏出安装包。
init_lib_search_dirs() {
  local dscc_root
  dscc_root="$(resolve_effective_dscc_dir)"

  local -a candidates=()
  if [[ -n "${dscc_root}" ]]; then
    candidates+=(
      "${dscc_root}/lib"
      "${dscc_root}/deps/lib"
      "${dscc_root}/build/lib"
      "${dscc_root}/deps/ycrypto/lib"
      "${dscc_root}/deps/wcdb/lib"
      "${dscc_root}/deps/fflib/lib"
      "${dscc_root}/third_party/linux/ycrypto/lib"
      "${dscc_root}/third_party/linux/wcdb/lib"
      "${dscc_root}/third_party/linux/fflib/lib"
    )
  fi
  if [[ -n "${GRPC_EL8_PREFIX:-}" ]]; then
    candidates+=("${GRPC_EL8_PREFIX}/lib")
  fi
  candidates+=(/usr/local/lib)

  DSCC_LIB_SEARCH_DIRS=()
  local dir
  for dir in "${candidates[@]}"; do
    if [[ -d "${dir}" ]]; then
      DSCC_LIB_SEARCH_DIRS+=("${dir}")
    fi
  done
}

find_lib_in_search_dirs() {
  local soname="$1" dir
  for dir in "${DSCC_LIB_SEARCH_DIRS[@]:-}"; do
    if [[ -n "${dir}" && -f "${dir}/${soname}" ]]; then
      printf '%s\n' "${dir}/${soname}"
      return 0
    fi
  done
  return 1
}

# SDK 附带的第三方运行时库。它们不一定出现在 ldd 的依赖闭包里（有的是 dlopen
# 的），所以在依赖收集之外再显式捞一遍。这里找不到不算错误——真正的硬性校验由
# stage_runtime_dependencies 的未解析依赖检查负责。
stage_vendor_libs() {
  shopt -s nullglob
  local dir pattern f base
  for dir in "${DSCC_LIB_SEARCH_DIRS[@]:-}"; do
    [[ -n "${dir}" ]] || continue
    for pattern in "${VENDOR_RUNTIME_PATTERNS[@]}"; do
      for f in "${dir}"/${pattern}; do
        [[ -f "${f}" ]] || continue
        base="$(basename "${f}")"
        # 先命中的搜索目录优先，不让排在后面的目录覆盖已暂存的同名库。
        if [[ -e "${STAGE_DIR}${APP_DIR}/lib/${base}" ]]; then
          continue
        fi
        install -m 0644 "${f}" "${STAGE_DIR}${APP_DIR}/lib/${base}"
      done
    done
  done
  shopt -u nullglob
}

stage_cli_payload() {
  local dv_bin_source="$1"
  local dvagent_bin_source="${2:-}"

  init_lib_search_dirs

  install -m 0755 "${dv_bin_source}" "${STAGED_DV_PATH}"
  if [[ -n "${dvagent_bin_source}" ]]; then
    install -m 0755 "${dvagent_bin_source}" "${STAGED_DVAGENT_PATH}"
  fi

  copy_runtime_tree_if_exists "${ROOT_DIR}/lib" "${STAGE_DIR}${APP_DIR}/lib"
  copy_runtime_tree_if_exists "${ROOT_DIR}/include" "${STAGE_DIR}${APP_DIR}/include"
  copy_runtime_tree_if_exists "/usr/local/include" "${STAGE_DIR}${APP_DIR}/include"

  stage_vendor_libs
}

# 输出 "<kind>\t<value>"：kind=resolved 时 value 是绝对路径，kind=missing 时
# value 是 ldd 解析不出来的 soname。
collect_deps() {
  local file="$1"
  # Resolve deps via the binary's own RUNPATH (e.g. /root/installed/lib), NOT the
  # caller's LD_LIBRARY_PATH. An interactive shell that has sourced the runtime env
  # carries LD_LIBRARY_PATH=/opt/datasafebox-cmd-cli/lib, which overrides RUNPATH and
  # would make ldd resolve libdscc_* to the *already-installed* (possibly stale) copy
  # under /opt — re-bundling the old lib into the new package and reintroducing the
  # very crash we just rebuilt to fix. Strip it so packaging is self-consistent.
  env -u LD_LIBRARY_PATH ldd "${file}" 2>/dev/null | awk '
    /=> \// {print "resolved\t" $3}
    # ldd 把找不到的依赖打成 "libfoo.so => not found"。这里过去只匹配已解析的
    # 行，未解析的被静默丢弃：SDK 一旦以 CMake 安装树形式提供（install 时会剥掉
    # RUNPATH），libdscc_core 就找不到自己的 libycrypto_*，而打包毫无察觉，直到
    # 目标机上 dvagentd 以 127 退出。单独标出来交给调用方兜底解析或让打包失败。
    /=> not found/ {print "missing\t" $1}
    /^\// {print "resolved\t" $1}
  ' | sort -u
}

skip_dep() {
  local base="$1"
  case "${base}" in
    # libgcc_s/libstdc++ 必须用目标机系统自带的那份，不能跟着构建机打包：
    # 一是 C++ 异常处理/unwind 表要求同一进程里只有一份，混进第二份来源不同
    # 的拷贝是经典的跨版本崩溃诱因；二是构建机上的版本会随基础镜像更新而漂移
    # （实测 Rocky 9 镜像曾把 libgcc 从 11.4.1 悄悄升级到 11.5.0-14.el9，其
    # libgcc_s.so.1 引用了 GLIBC_2.35 符号，超出 EL9 自身 glibc 2.34 的基线，
    # 导致 rpm 包在目标机上直接不可用）。和 libc/libpthread 等归为一类，
    # 一律交给目标系统的包管理器解决，参见 build_rpm.sh/build_deb.sh 里对应
    # 的 Requires/Depends 声明。
    linux-vdso.so*|ld-linux*.so*|libc.so*|libm.so*|libpthread.so*|librt.so*|libdl.so*|libnss_*.so*|libresolv.so*|libgcc_s.so*|libstdc++.so*)
      return 0
      ;;
    *)
      return 1
      ;;
  esac
}

stage_runtime_dependencies() {
  init_lib_search_dirs

  declare -A seen=()
  declare -A unresolved=()
  # Seed with every shipped binary so each one's runtime libs are bundled: dv
  # (thin client), dvagentd (CoreLib, gRPC, protobuf, libnl) and, when the WebUI
  # is built, dvwebd. The gateway must be seeded in its own right — a library
  # only it links against is reachable from neither of the other two, and would
  # otherwise ship missing.
  local queue=("${STAGED_DV_PATH}")
  if [[ -f "${STAGED_DVAGENT_PATH}" ]]; then
    queue+=("${STAGED_DVAGENT_PATH}")
  fi
  if [[ -f "${STAGED_DVWEBD_PATH}" ]]; then
    queue+=("${STAGED_DVWEBD_PATH}")
  fi
  local current kind dep base resolved

  while ((${#queue[@]} > 0)); do
    current="${queue[0]}"
    queue=("${queue[@]:1}")

    while IFS=$'\t' read -r kind dep; do
      [[ -n "${dep}" ]] || continue
      base="$(basename "${dep}")"
      if skip_dep "${base}"; then
        continue
      fi
      if [[ -n "${seen[${base}]:-}" ]]; then
        continue
      fi

      if [[ "${kind}" == "missing" ]]; then
        # ldd 解析不出来，通常是 SDK 以 CMake 安装树提供、RUNPATH 被 install
        # 剥离，libdscc_core 因此找不到 libycrypto_*。注意 DT_RUNPATH 不沿依赖
        # 链继承（只对携带它的对象自身的 DT_NEEDED 生效），所以 dv/dvagentd 自
        # 己的 RUNPATH 救不了它——只能显式到 SDK 的库目录里找。
        if ! resolved="$(find_lib_in_search_dirs "${base}")"; then
          unresolved["${base}"]="${current}"
          continue
        fi
        dep="${resolved}"
      fi

      [[ -f "${dep}" ]] || continue
      seen["${base}"]=1
      install -m 0644 "${dep}" "${STAGE_DIR}${APP_DIR}/lib/${base}"
      queue+=("${STAGE_DIR}${APP_DIR}/lib/${base}")
    done < <(collect_deps "${current}")
  done

  # 某个 soname 可能先从 A 的 ldd 里以 missing 出现，之后才经由 B 的 RUNPATH 被
  # 解析并暂存。只有遍历结束仍未落到包里的才算真的缺失。
  local missing_base failed=0
  for missing_base in "${!unresolved[@]}"; do
    if [[ -n "${seen[${missing_base}]:-}" ]]; then
      continue
    fi
    echo "ERROR: unresolved runtime dependency: ${missing_base} (needed by ${unresolved[${missing_base}]})" >&2
    failed=1
  done

  # 宁可在构建机上停下，也不要产出一个装到目标机才以 127 退出的包。
  if ((failed)); then
    echo "ERROR: searched: ${DSCC_LIB_SEARCH_DIRS[*]:-<none>}" >&2
    fail "refusing to build a package whose binaries have unresolved shared libraries"
  fi
}

# 用 origin 相对路径覆盖构建树绝对 RPATH/RUNPATH（二进制与捆绑 .so 同步改写，
# 满足 DT_RUNPATH 不沿依赖链继承的装载规则）。dvagent.service 不再设置
# LD_LIBRARY_PATH（新版 trammel 会在 execve 阶段拒绝对带注入类环境变量的
# dvagentd 授予控制权限），因此 deb 与 rpm 均依赖此步在目标机定位私有库。
rewrite_staged_elf_rpaths() {
  local target_root="${1:-${STAGE_DIR}}"
  if ! command -v patchelf >/dev/null 2>&1; then
    fail "patchelf not found; required to rewrite staged ELF RPATHs to \$ORIGIN:\$ORIGIN/../lib"
  fi
  "${PYTHON}" -I - "${target_root}" <<'PY'
from pathlib import Path
import subprocess
import sys

for path in Path(sys.argv[1]).rglob("*"):
    if path.is_file() and not path.is_symlink():
        with path.open("rb") as stream:
            is_elf = stream.read(4) == b"\x7fELF"
        if is_elf:
            subprocess.run(["patchelf", "--set-rpath", "$ORIGIN:$ORIGIN/../lib", str(path)], check=True)
PY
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

# systemd 单元的安装目录随包格式而异（deb 惯例 /lib/systemd/system，rpm 惯例
# /usr/lib/systemd/system——EL 系统的 systemd 包只承认后者是 vendor 单元目录）。
# 调用方需在调用本函数前设置 SYSTEMD_UNIT_DIR。
install_systemd_unit() {
  : "${SYSTEMD_UNIT_DIR:?SYSTEMD_UNIT_DIR must be set before calling install_systemd_unit}"

  local unit_source="${ROOT_DIR}/packaging/dvagent.service"
  if [[ ! -f "${unit_source}" ]]; then
    fail "missing systemd unit: ${unit_source}"
  fi
  mkdir -p "${STAGE_DIR}${SYSTEMD_UNIT_DIR}"
  install -m 0644 "${unit_source}" "${STAGE_DIR}${SYSTEMD_UNIT_DIR}/dvagent.service"
  # Windows checkout 的 CRLF 续行不被 systemd 239 接受；只规范化暂存文件的行尾。
  sed -i 's/\r$//' "${STAGE_DIR}${SYSTEMD_UNIT_DIR}/dvagent.service"

  # 可视化网关的单元只在实际打包了 dvwebd 时安装，否则会留下一个必然启动失败的服务。
  if [[ -n "${DVWEBD_BIN_SOURCE:-}" ]]; then
    local web_unit="${ROOT_DIR}/packaging/dvweb.service"
    if [[ ! -f "${web_unit}" ]]; then
      fail "missing systemd unit: ${web_unit}"
    fi
    install -m 0644 "${web_unit}" "${STAGE_DIR}${SYSTEMD_UNIT_DIR}/dvweb.service"
    sed -i 's/\r$//' "${STAGE_DIR}${SYSTEMD_UNIT_DIR}/dvweb.service"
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
  install -m 0755 "${DVWEBD_BIN_SOURCE}" "${STAGED_DVWEBD_PATH}"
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
      \( -path './test' -o -path './.git' -o -path './ci' \) -prune -o \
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

  local cmd=("${PYTHON}" "${OBFUSCATE_SCRIPT}" \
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

# Keep C string quoting local to kbuild, not the recursive make command.
ifneq ($(KERNELRELEASE),)
# Strict POSIX sh validation of build-time overrides (BLD-01): reject quotes,
# shell metacharacters, newlines, relative paths, and parent-dir traversals.
ft_squote = '
ft_validate_hash = $(if $(filter ok,$(shell FT_V='$(subst $(strip $(ft_squote)),'\'',$(1))' awk 'BEGIN { v = ENVIRON["FT_V"]; if (index(v, "\n") == 0 && length(v) == 64 && v ~ /^[0-9a-fA-F]+$$/) print "ok" }')),$(1),$(error invalid $(2): expected 64 hex digits))
ft_validate_path = $(if $(filter ok,$(shell FT_V='$(subst $(strip $(ft_squote)),'\'',$(1))' awk 'BEGIN { v = ENVIRON["FT_V"]; if (index(v, "\n") == 0 && v ~ /^\/[A-Za-z0-9._\/@:+-]+$$/ && v !~ /\/\.\.(\/|$$)/) print "ok" }')),$(1),$(error invalid $(2): expected safe absolute path))

ifneq ($(strip $(value DVAGENT_HASH_OVERRIDE)),)
    ft_dvagent_hash := $(call ft_validate_hash,$(value DVAGENT_HASH_OVERRIDE),DVAGENT_HASH_OVERRIDE)
    ccflags-y += -DFT_DVAGENT_HASH_OVERRIDE='"$(ft_dvagent_hash)"'
endif
ifneq ($(strip $(value DVAGENT_PATH_OVERRIDE)),)
    ft_dvagent_path := $(call ft_validate_path,$(value DVAGENT_PATH_OVERRIDE),DVAGENT_PATH_OVERRIDE)
    ccflags-y += -DFT_DVAGENT_PATH_OVERRIDE='"$(ft_dvagent_path)"'
endif

ifneq ($(strip $(value MKFS_EXT4_HASH_OVERRIDE)),)
    ft_mkfs_hash := $(call ft_validate_hash,$(value MKFS_EXT4_HASH_OVERRIDE),MKFS_EXT4_HASH_OVERRIDE)
    ccflags-y += -DFT_MKFS_EXT4_HASH_OVERRIDE='"$(ft_mkfs_hash)"'
endif
ifneq ($(strip $(value MKFS_EXT4_PATH_OVERRIDE)),)
    ft_mkfs_path := $(call ft_validate_path,$(value MKFS_EXT4_PATH_OVERRIDE),MKFS_EXT4_PATH_OVERRIDE)
    ccflags-y += -DFT_MKFS_EXT4_PATH_OVERRIDE='"$(ft_mkfs_path)"'
endif
ifneq ($(strip $(value BLKID_HASH_OVERRIDE)),)
    ft_blkid_hash := $(call ft_validate_hash,$(value BLKID_HASH_OVERRIDE),BLKID_HASH_OVERRIDE)
    ccflags-y += -DFT_BLKID_HASH_OVERRIDE='"$(ft_blkid_hash)"'
endif
ifneq ($(strip $(value BLKID_PATH_OVERRIDE)),)
    ft_blkid_path := $(call ft_validate_path,$(value BLKID_PATH_OVERRIDE),BLKID_PATH_OVERRIDE)
    ccflags-y += -DFT_BLKID_PATH_OVERRIDE='"$(ft_blkid_path)"'
endif

ifeq ($(FT_REQUIRE_FULL_COMPAT),1)
ccflags-y += -DFT_REQUIRE_FULL_COMPAT=1
endif
ifeq ($(FT_REQUIRE_PIPE_GUARD),0)
ccflags-y += -DFT_REQUIRE_PIPE_GUARD=0
else ifeq ($(FT_REQUIRE_PIPE_GUARD),1)
ccflags-y += -DFT_REQUIRE_PIPE_GUARD=1
endif

# kbuild pass: compile actual header signatures with warnings as errors.
# All event transports default off; only the exact audited fallback may replace
# native multicast permission enforcement. Missing facts never grant support.
# Vendor backports are detected from BOTH actual LSM header members.
# Keep this exact snippet in bundled module Makefiles as well.
ft_ioctl_probe = $(call try-run,printf '%b\n' '\043include <linux/lsm_hooks.h>' 'int ft_probe(void); int ft_probe(void) { return sizeof(((struct security_hook_heads *)0)->$(1)) + sizeof(((union security_list_options *)0)->$(1)); }' | $(CC) $(KBUILD_CPPFLAGS) $(KBUILD_CFLAGS) $(LINUXINCLUDE) -Werror -x c -c -o "$$TMP" -,1,0)
# Octal C commas avoid make's argument separator in compile probes.
# Per-file modname_flags are not in KBUILD_CFLAGS: provide the quoted context
# that networking headers need, without redefining a caller-supplied modname.
ft_api_probe = $(call try-run,printf '%b\n' '\043ifndef KBUILD_MODNAME' '\043define KBUILD_MODNAME "trammel_probe"' '\043endif' $(1) | $(CC) $(KBUILD_CPPFLAGS) $(KBUILD_CFLAGS) $(LINUXINCLUDE) -Werror -x c -c -o "$$TMP" -,1,0)
ccflags-y += -DFT_LSM_HAS_HLIST=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' 'typedef char ft_head[__builtin_types_compatible_p(__typeof__(((struct security_hook_list *)0)->head)\054 struct hlist_head *) ? 1 : -1];' 'typedef char ft_node[__builtin_types_compatible_p(__typeof__(((struct security_hook_list *)0)->list)\054 struct hlist_node) ? 1 : -1];')
ccflags-y += -DFT_LSM_FILE_OPEN_HAS_CRED=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' 'typedef char ft_open[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->file_open)\054 int (*)(struct file *\054 const struct cred *)) ? 1 : -1];')
ccflags-y += -DFT_TASK_KILL_USES_KERNEL_SIGINFO=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' 'typedef char ft_kill[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->task_kill)\054 int (*)(struct task_struct *\054 struct kernel_siginfo *\054 int\054 const struct cred *)) ? 1 : -1];')
ccflags-y += -DFT_TASK_WORK_HAS_NOTIFY_MODE=$(call ft_api_probe,'\043include <linux/task_work.h>' 'typedef char ft_notify[sizeof(enum task_work_notify_mode)];' 'int ft_probe(void); int ft_probe(void) { return TWA_RESUME; }')
# Vendor kernels backport the maple-tree VMA iterator without a version bump.
ccflags-y += -DFT_VMA_HAS_ITERATOR=$(call ft_api_probe,'\043include <linux/mm.h>' 'int ft_probe(void); int ft_probe(void) { VMA_ITERATOR(vmi, (struct mm_struct *)0, 0); (void)vmi; return 0; }')
# Resolve stacked-fs (overlayfs) backing dentries via d_real() without touching
# private filesystem layouts (4.19-6.4 take inode; 6.5+ take enum d_real_type).
ccflags-y += -DFT_D_REAL_TAKES_INODE=$(call ft_api_probe,'\043include <linux/dcache.h>' 'typedef char ft_dreal[__builtin_types_compatible_p(__typeof__(&d_real)\054 struct dentry *(*)(struct dentry *\054 const struct inode *)) ? 1 : -1];')
ccflags-y += -DFT_D_REAL_TAKES_TYPE=$(call ft_api_probe,'\043include <linux/dcache.h>' 'int ft_probe(struct dentry *d); int ft_probe(struct dentry *d) { return d_real(d\054 D_REAL_DATA) != (struct dentry *)0; }')
# Linux 6.6 converted struct nsproxy.count from atomic_t to refcount_t.
ccflags-y += -DFT_NSPROXY_COUNT_IS_REFCOUNT=$(call ft_api_probe,'\043include <linux/nsproxy.h>' '\043include <linux/refcount.h>' 'typedef char ft_nsc[__builtin_types_compatible_p(__typeof__(((struct nsproxy *)0)->count)\054 refcount_t) ? 1 : -1];')
ccflags-y += -DFT_LSM_XATTR_HAS_IDMAP=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' 'typedef char ft_xattr[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->inode_setxattr)\054 int (*)(struct mnt_idmap *\054 struct dentry *\054 const char *\054 const void *\054 size_t\054 int)) ? 1 : -1];')
ccflags-y += -DFT_LSM_XATTR_HAS_USERNS=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' 'typedef char ft_xattr[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->inode_setxattr)\054 int (*)(struct user_namespace *\054 struct dentry *\054 const char *\054 const void *\054 size_t\054 int)) ? 1 : -1];')
ccflags-y += -DFT_LSM_SETATTR_HAS_IDMAP=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' 'typedef char ft_setattr[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->inode_setattr)\054 int (*)(struct mnt_idmap *\054 struct dentry *\054 struct iattr *)) ? 1 : -1];')
# A partial ACL backport enables the full guarded hook set and fails to compile.
ft_acl_hooks := $(foreach h,inode_set_acl inode_get_acl inode_remove_acl,$(call ft_ioctl_probe,$(h)))
ccflags-y += -DFT_HAS_ACL_HOOKS=$(if $(filter 1,$(ft_acl_hooks)),1,0)
# key_permission switched from unsigned bitmask (4.18-5.4) to enum key_need_perm (5.5+).
ccflags-y += -DFT_LSM_KEY_PERM_USES_ENUM=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' '\043ifdef CONFIG_KEYS' 'typedef char ft_keyp[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->key_permission)\054 int (*)(key_ref_t\054 const struct cred *\054 enum key_need_perm)) ? 1 : -1];' '\043else' '\043error no keys' '\043endif')
ccflags-y += -DFT_LSM_HAS_SCTP_BIND_CONNECT=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' '\043ifdef CONFIG_SECURITY_NETWORK' 'typedef char ft_sctp[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->sctp_bind_connect)\054 int (*)(struct sock *\054 int\054 struct sockaddr *\054 int)) ? 1 : -1];' '\043else' '\043error no net' '\043endif')
ccflags-y += -DFT_LSM_HAS_BPF_HOOKS=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' '\043ifdef CONFIG_BPF_SYSCALL' 'typedef char ft_bpf[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->bpf)\054 int (*)(int\054 union bpf_attr *\054 unsigned int)) ? 1 : -1];' 'typedef char ft_bpfm[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->bpf_map)\054 int (*)(struct bpf_map *\054 fmode_t)) ? 1 : -1];' 'typedef char ft_bpfp[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->bpf_prog)\054 int (*)(struct bpf_prog *)) ? 1 : -1];' '\043else' '\043error no bpf' '\043endif')
ccflags-y += -DFT_LSM_HAS_PERF_EVENT_HOOKS=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' '\043include <linux/perf_event.h>' '\043ifdef CONFIG_PERF_EVENTS' 'typedef char ft_peo[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->perf_event_open)\054 int (*)(struct perf_event_attr *\054 int)) ? 1 : -1];' 'typedef char ft_pea[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->perf_event_alloc)\054 int (*)(struct perf_event *)) ? 1 : -1];' 'typedef char ft_pet[__builtin_types_compatible_p(__typeof__(((struct perf_event *)0)->hw.target)\054 struct task_struct *) ? 1 : -1];' '\043else' '\043error no perf' '\043endif')
ccflags-y += -DFT_LSM_HAS_FS_CONTEXT_PARSE_PARAM=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' '\043include <linux/fs_context.h>' 'typedef char ft_fcp[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->fs_context_parse_param)\054 int (*)(struct fs_context *\054 struct fs_parameter *)) ? 1 : -1];')
ccflags-y += -DFT_LSM_HAS_URING_HOOKS=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' '\043ifdef CONFIG_IO_URING' 'typedef char ft_uoc[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->uring_override_creds)\054 int (*)(const struct cred *)) ? 1 : -1];' 'typedef char ft_usq[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->uring_sqpoll)\054 int (*)(void)) ? 1 : -1];' '\043else' '\043error no uring' '\043endif')
ccflags-y += -DFT_LSM_HAS_URING_CMD=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' '\043ifdef CONFIG_IO_URING' 'typedef char ft_ucmd[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->uring_cmd)\054 int (*)(struct io_uring_cmd *)) ? 1 : -1];' '\043else' '\043error no uring' '\043endif')
# Ioctl registration needs exact head AND callback types, not just member names.
# Unknown/malformed probe output must never become verified member absence.
ft_ioctl_probe_result = $(if $(filter 1,$(words $(1))),$(if $(filter 1,$(1)),1,$(if $(filter 0,$(1)),0,-1)),-1)
ft_ioctl_type_probe = $(call ft_api_probe,'\043include <linux/lsm_hooks.h>' 'typedef char ft_head[__builtin_types_compatible_p(__typeof__(((struct security_hook_heads *)0)->$(1))\054 struct hlist_head) ? 1 : -1];' 'typedef char ft_ioctl[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->$(1))\054 int (*)(struct file *\054 unsigned int\054 unsigned long)) ? 1 : -1];')
# Probe each compat member separately: a partial/wrong-type backport is not absence.
# A void expression also detects legal non-pointer/bitfield members.
ft_ioctl_member_probe = $(call ft_api_probe,'\043include <linux/lsm_hooks.h>' 'int ft_probe(void); int ft_probe(void) { (void)((($(1) *)0)->file_ioctl_compat); return 0; }')
ccflags-y += -DFT_LSM_HAS_FILE_IOCTL=$(call ft_ioctl_probe_result,$(call ft_ioctl_type_probe,file_ioctl))
ccflags-y += -DFT_LSM_HAS_FILE_IOCTL_COMPAT=$(call ft_ioctl_probe_result,$(call ft_ioctl_type_probe,file_ioctl_compat))
ccflags-y += -DFT_LSM_IOCTL_COMPAT_HEAD_PRESENT=$(call ft_ioctl_probe_result,$(call ft_ioctl_member_probe,struct security_hook_heads))
ccflags-y += -DFT_LSM_IOCTL_COMPAT_UNION_PRESENT=$(call ft_ioctl_probe_result,$(call ft_ioctl_member_probe,union security_list_options))
# Only the audited official Anolis/CentOS packages use this shared-dispatch
# exception. This checks the audit's release/config scope, not provenance of
# modified sources.
ft_ioctl_anolis_shared_probe = $(call ft_api_probe,'\043include <generated/utsrelease.h>' '\043include <linux/compat.h>' '\043if defined(CONFIG_X86_64) && defined(CONFIG_COMPAT) && defined(CONFIG_IA32_EMULATION) && !defined(CONFIG_X86_X32) && !defined(CONFIG_X86_X32_ABI)' 'typedef char ft_release[(__builtin_strcmp(UTS_RELEASE\054 "4.18.0-553.172.1.0.1.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-28.7.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-28.4.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-18.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-19.9.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-16.3.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-12.1.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.84-10.3.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.60-9.al8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-14.1.an23.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-348.7.1.el8_5.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-305.25.1.el8_4.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-240.22.1.el8_3.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-193.28.1.el8_2.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-80.11.2.el8_0.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-553.6.1.el8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.14.0-70.el9.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.14.0-162.6.1.el9_1.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.14.0-284.11.1.el9_2.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.14.0-362.8.1.el9_3.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-193.70.1.an8_2.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-26.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-348.2.1.an8_4.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-372.32.1.an8_6.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-477.36.1.0.1.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-553.46.1.0.1.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-27.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-27.8.an8.x86_64") == 0) ? 1 : -1];' '\043elif defined(CONFIG_X86_64) && defined(CONFIG_COMPAT) && defined(CONFIG_IA32_EMULATION) && defined(CONFIG_X86_X32) && defined(CONFIG_X86_X32_ABI)' 'typedef char ft_release[__builtin_strcmp(UTS_RELEASE\054 "4.18.20-041820-generic") == 0 ? 1 : -1];' '\043elif defined(CONFIG_ARM64) && defined(CONFIG_COMPAT)' 'typedef char ft_release[(__builtin_strcmp(UTS_RELEASE\054 "4.18.0-553.172.1.0.1.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-28.7.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-28.4.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-18.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-19.9.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-16.3.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-12.1.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.84-10.3.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.60-9.al8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-14.1.an23.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.20-041820-generic") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-26.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-477.36.1.0.1.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.0-553.46.1.0.1.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-27.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-27.8.an8.aarch64") == 0) ? 1 : -1];' '\043else' '\043error outside audited Anolis/CentOS ioctl configuration' '\043endif' 'int ft_probe(void); int ft_probe(void) { return in_compat_syscall(); }')
ft_ioctl_x32_probe = $(call ft_api_probe,'\043include <generated/utsrelease.h>' '\043if !defined(CONFIG_X86_64) || !defined(CONFIG_COMPAT) || !defined(CONFIG_IA32_EMULATION) || !defined(CONFIG_X86_X32) || !defined(CONFIG_X86_X32_ABI)' '\043error x32 syscall context not proved' '\043endif' 'typedef char ft_release[__builtin_strcmp(UTS_RELEASE\054 "4.18.20-041820-generic") == 0 ? 1 : -1];')
ccflags-y += -DFT_IOCTL_AUDITED_X32=$(call ft_ioctl_probe_result,$(ft_ioctl_x32_probe))
ccflags-y += -DFT_IOCTL_AUDITED_SHARED_DISPATCH=$(call ft_ioctl_probe_result,$(ft_ioctl_anolis_shared_probe))
# All topology hooks are required for the optional directory capability.
ft_directory_hooks := $(foreach h,sb_mount sb_umount sb_pivotroot,$(call ft_ioctl_probe,$(h)))

# New mount API is independent of the three legacy topology hooks.
ft_move_mount_hook := $(call ft_ioctl_probe,move_mount)
ccflags-y += -DFT_LSM_HAS_MOVE_MOUNT=$(ft_move_mount_hook)
ft_uapi_mount := $(call ft_api_probe,'\043include <uapi/linux/mount.h>' 'typedef char ft_flags[(MS_MOVE && MS_BIND) ? 1 : -1];')
ccflags-y += -DFT_HAS_UAPI_MOUNT=$(ft_uapi_mount)
ft_directory_legacy_probe = $(call ft_api_probe,'\043include <generated/utsrelease.h>' '\043if !defined(CONFIG_X86_64) && !defined(CONFIG_ARM64)' '\043error unaudited legacy topology architecture' '\043endif' 'typedef char ft_release[__builtin_strcmp(UTS_RELEASE\054 "4.18.20-041820-generic") == 0 ? 1 : -1];')
# Only this exact source-proved legacy target may omit the new syscall/hook.
ifeq ($(filter 0,$(ft_directory_hooks)),)
ifneq ($(filter 1,$(ft_move_mount_hook) $(ft_directory_legacy_probe)),)
ccflags-y += -DFT_LSM_HAS_DIRECTORY_TOPOLOGY=1
endif
endif

# Exact public interfaces plus audited 5.4 x86_64 namespace lifecycle semantics.
ccflags-y += -DFT_LSM_HAS_NFS_MOUNT_OPTS=$(call ft_api_probe,'\043include <linux/lsm_hooks.h>' 'typedef char ft_set[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->sb_set_mnt_opts)\054 int (*)(struct super_block *\054 void *\054 unsigned long\054 unsigned long *)) ? 1 : -1];' 'typedef char ft_clone[__builtin_types_compatible_p(__typeof__(((union security_list_options *)0)->sb_clone_mnt_opts)\054 int (*)(const struct super_block *\054 struct super_block *\054 unsigned long\054 unsigned long *)) ? 1 : -1];' 'typedef char ft_heads[sizeof(((struct security_hook_heads *)0)->sb_set_mnt_opts) + sizeof(((struct security_hook_heads *)0)->sb_clone_mnt_opts)];')
ccflags-y += -DFT_NFS_MOUNT_API=$(call ft_api_probe,'\043include <linux/version.h>' '\043include <linux/nfs_fs.h>' '\043include <linux/nfs_fs_sb.h>' '\043include <linux/mnt_namespace.h>' '\043include <linux/nsproxy.h>' '\043include <linux/fs_context.h>' '\043include <linux/mount.h>' '\043include <linux/ftrace.h>' '\043include <linux/kprobes.h>' '\043include <linux/seqlock.h>' '\043if LINUX_VERSION_CODE < KERNEL_VERSION(5\054 4\054 0) || LINUX_VERSION_CODE >= KERNEL_VERSION(5\054 5\054 0) || !defined(CONFIG_X86_64) || !defined(CONFIG_DYNAMIC_FTRACE_WITH_REGS) || !defined(CONFIG_FUNCTION_TRACER) || !defined(CONFIG_PROC_SYSCTL) || !defined(CONFIG_KPROBES) || !IS_ENABLED(CONFIG_NFS_FS)' '\043error unaudited NFS lifecycle or missing mandatory tracing' '\043endif' 'typedef char ft_copy[__builtin_types_compatible_p(__typeof__(&copy_mnt_ns)\054 struct mnt_namespace *(*)(unsigned long\054 struct mnt_namespace *\054 struct user_namespace *\054 struct fs_struct *)) ? 1 : -1];' 'typedef char ft_current[__builtin_types_compatible_p(__typeof__(&is_current_mnt_ns)\054 int (*)(struct vfsmount *)) ? 1 : -1];' 'typedef char ft_mount[__builtin_types_compatible_p(__typeof__(&vfs_create_mount)\054 struct vfsmount *(*)(struct fs_context *)) ? 1 : -1];' 'int ft_probe(struct super_block *s\054 struct inode *i); int ft_probe(struct super_block *s\054 struct inode *i) { struct nfs_server *n = NFS_SB(s); return sizeof(n->nfs_client->cl_addr) + sizeof(n->fsid.major) + sizeof(n->fsid.minor) + sizeof(s->s_mounts) + NFS_FH(i)->size + FTRACE_OPS_FL_IPMODIFY + FTRACE_OPS_FL_SAVE_REGS; }')
ccflags-y += -DFT_NFS_FTRACE_REGS=$(call ft_api_probe,'\043include <linux/ftrace.h>' 'typedef char ft_callback[__builtin_types_compatible_p(ftrace_func_t\054 void (*)(unsigned long\054 unsigned long\054 struct ftrace_ops *\054 struct ftrace_regs *)) ? 1 : -1];' 'void ft_probe(struct ftrace_regs *r); void ft_probe(struct ftrace_regs *r) { instruction_pointer_set(ftrace_get_regs(r)\054 0); }')
ccflags-y += -DFT_NFS_FTRACE_PTREGS=$(call ft_api_probe,'\043include <linux/ftrace.h>' 'typedef char ft_callback[__builtin_types_compatible_p(ftrace_func_t\054 void (*)(unsigned long\054 unsigned long\054 struct ftrace_ops *\054 struct pt_regs *)) ? 1 : -1];' 'void ft_probe(struct pt_regs *r); void ft_probe(struct pt_regs *r) { instruction_pointer_set(r\054 0); }')

# Never use grep or sizeof(bitfield) to infer native multicast permissions.
ft_genl_probe_result = $(if $(filter 1,$(call ft_ioctl_probe_result,$(1))),1,0)
ft_genl_flags_probe = $(call ft_api_probe,'\043include <net/genetlink.h>' 'int ft_probe(void); int ft_probe(void) { struct genl_multicast_group g = { .flags = GENL_MCAST_CAP_SYS_ADMIN }; return g.flags; }')
ft_genl_cap_probe = $(call ft_api_probe,'\043include <net/genetlink.h>' 'int ft_probe(void); int ft_probe(void) { struct genl_multicast_group g = { .cap_sys_admin = 1 }; return g.cap_sys_admin; }')
ccflags-y += -DFT_GENL_HAS_MCAST_FLAGS=$(call ft_genl_probe_result,$(ft_genl_flags_probe))
ccflags-y += -DFT_GENL_HAS_MCAST_CAP_SYS_ADMIN=$(call ft_genl_probe_result,$(ft_genl_cap_probe))
# Receiver lifetime is a separate source audit, NOT an ioctl dispatch fact.
# Exact official package source audit; see test/models/kernel-source-audits.txt. The receiver
# proof does not require in_compat_syscall or any ioctl hook. New package profiles
# require matching official source/input evidence, never a version/vendor range.
ft_genl_anolis_receiver_probe = $(call ft_api_probe,'\043include <generated/utsrelease.h>' '\043if defined(CONFIG_X86_64)' 'typedef char ft_release[(__builtin_strcmp(UTS_RELEASE\054 "4.18.0-553.172.1.0.1.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-28.7.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-18.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-19.9.an8.x86_64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.20-041820-generic") == 0) ? 1 : -1];' '\043elif defined(CONFIG_ARM64)' 'typedef char ft_release[(__builtin_strcmp(UTS_RELEASE\054 "4.18.0-553.172.1.0.1.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.19.91-28.7.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-18.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "5.10.134-19.9.an8.aarch64") == 0 || __builtin_strcmp(UTS_RELEASE\054 "4.18.20-041820-generic") == 0) ? 1 : -1];' '\043else' '\043error outside audited Anolis receiver architecture' '\043endif')
ft_genl_audited_receiver_lifetime := $(call ft_genl_probe_result,$(ft_genl_anolis_receiver_probe))
ccflags-y += -DFT_GENL_AUDITED_RECEIVER_LIFETIME=$(ft_genl_audited_receiver_lifetime)
# Compile every borrowed receiver/file and filtered-send interface actually used.
ft_genl_filtered_probe = $(call ft_api_probe,'\043include <net/genetlink.h>' '\043include <linux/capability.h>' '\043include <linux/compiler.h>' '\043include <linux/cred.h>' '\043include <linux/net.h>' '\043include <linux/netlink.h>' '\043include <net/net_namespace.h>' '\043include <net/sock.h>' 'typedef char ft_broadcast[__builtin_types_compatible_p(__typeof__(&netlink_broadcast_filtered)\054 int (*)(struct sock *\054 struct sk_buff *\054 __u32\054 __u32\054 gfp_t\054 int (*)(struct sock *\054 struct sk_buff *\054 void *)\054 void *)) ? 1 : -1];' 'typedef char ft_capable[__builtin_types_compatible_p(__typeof__(&file_ns_capable)\054 bool (*)(const struct file *\054 struct user_namespace *\054 int)) ? 1 : -1];' 'typedef char ft_offset[__builtin_types_compatible_p(__typeof__(((struct genl_family *)0)->mcgrp_offset)\054 unsigned int) ? 1 : -1];' 'typedef char ft_groups[(__builtin_types_compatible_p(__typeof__(((struct genl_family *)0)->n_mcgrps)\054 u8) || __builtin_types_compatible_p(__typeof__(((struct genl_family *)0)->n_mcgrps)\054 unsigned int)) ? 1 : -1];' 'typedef char ft_genl_sock[__builtin_types_compatible_p(__typeof__(init_net.genl_sock)\054 struct sock *) ? 1 : -1];' 'typedef char ft_socket[__builtin_types_compatible_p(__typeof__(((struct sock *)0)->sk_socket)\054 struct socket *) ? 1 : -1];' 'typedef char ft_file[__builtin_types_compatible_p(__typeof__(((struct socket *)0)->file)\054 struct file *) ? 1 : -1];' 'typedef char ft_dst[__builtin_types_compatible_p(__typeof__(NETLINK_CB((struct sk_buff *)0).dst_group)\054 __u32) ? 1 : -1];' 'int ft_probe(struct sock *sk\054 struct sk_buff *skb); int ft_probe(struct sock *sk\054 struct sk_buff *skb) { struct socket *sock = READ_ONCE(sk->sk_socket); struct file *file = READ_ONCE(sock->file); NETLINK_CB(skb).dst_group = 1; return net_eq(sock_net(sk)\054 &init_net) && file_ns_capable(file\054 &init_user_ns\054 CAP_SYS_ADMIN); }')
# Read the ACTUAL target's export table, not declarations or symbol addresses.
# Reject missing/malformed tables and duplicate, namespaced or non-vmlinux
# required exports. GPL exports are usable by this GPL module. No fallback
# imports appear in native transport builds (the source excludes that branch).
ft_genl_symvers = $(or $(wildcard $(KDIR)/Module.symvers),$(wildcard $(objtree)/Module.symvers))
ft_genl_exports_probe = $(shell test -r "$(ft_genl_symvers)" && test -s "$(ft_genl_symvers)" && awk 'BEGIN { n=split("netlink_broadcast_filtered file_ns_capable init_net init_user_ns", a); for (i=1;i<=n;i++) need[a[i]]=1 } NF < 4 || NF > 5 || length($$1) != 10 || $$1 !~ /^0x[0-9a-fA-F]+$$/ || $$2 !~ /^[0-9a-zA-Z_]+$$/ || $$4 !~ /^EXPORT_SYMBOL(_GPL)?$$/ { bad=1 } ($$2 in need) { seen[$$2]++; if ($$3 != "vmlinux" || NF != 4) bad=1 } END { for (s in need) if (seen[s] != 1) bad=1; print bad ? 0 : 1 }' "$(ft_genl_symvers)" 2>/dev/null || printf '0\n')
ft_genl_filtered_safe := $(if $(filter 1,$(ft_genl_audited_receiver_lifetime)),$(if $(filter 1,$(call ft_genl_probe_result,$(ft_genl_exports_probe))),$(call ft_genl_probe_result,$(ft_genl_filtered_probe)),0),0)
ccflags-y += -DFT_GENL_HAS_FILTERED_MULTICAST=$(ft_genl_filtered_safe)

ccflags-y += -Werror=incompatible-pointer-types -Wframe-larger-than=1024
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
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" EXTRA_CFLAGS="$(EXTRA_CFLAGS)" modules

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
		$(MAKE) -C "$(KDIR)" M="$(CURDIR)" clean; \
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
  while IFS= read -r -d '' staged_path; do
    staged_sources+=("${staged_path}")
  done < <(find "${DKMS_STAGE_SOURCE_DIR}" -type f -name '*.c' -print0 | sort -z)
  while IFS= read -r -d '' staged_path; do
    staged_headers+=("${staged_path}")
  done < <(find "${DKMS_STAGE_SOURCE_DIR}" -type f -name '*.h' -print0 | sort -z)

  if [[ ! -f "${DKMS_STAGE_SOURCE_DIR}/trammel.c" ]]; then
    fail "missing flattened staged trammel source: ${DKMS_STAGE_SOURCE_DIR}/trammel.c"
  fi

  if [[ ${#staged_sources[@]} -ne 1 || "${staged_sources[0]}" != "${DKMS_STAGE_SOURCE_DIR}/trammel.c" ]]; then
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

  find "${DKMS_STAGE_SOURCE_DIR}" -mindepth 1 -type d -empty -delete

  write_bundled_trammel_makefile
}

# manage.sh 里"缺头文件/需要重跑安装步骤"的提示语跟包管理器绑定（apt vs dnf,
# dpkg-reconfigure vs 没有等价物），必须由调用方在调用本函数前设置，不能写死。
write_manage_script() {
  : "${MANAGE_HEADERS_HINT:?MANAGE_HEADERS_HINT must be set before calling write_manage_script}"
  : "${MANAGE_RETRY_HINT:?MANAGE_RETRY_HINT must be set before calling write_manage_script}"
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

# Check the actual file selected by kmod, not just the resident module.
# Kernel-release metadata does not establish file ownership or module version.
validate_disk_module() {
  if ! command -v modinfo >/dev/null 2>&1; then
    warn "modinfo is not available on this system."
    return 1
  fi
  if ! disk_module_path="\$(modinfo -k "\${CURRENT_KERNEL_RELEASE}" -n "\${MODULE_NAME}")"; then
    warn "cannot resolve \${MODULE_NAME} on disk for kernel \${CURRENT_KERNEL_RELEASE}."
    return 1
  fi
  if [ "\${disk_module_path}" = "(builtin)" ] || [ ! -f "\${disk_module_path}" ]; then
    warn "\${MODULE_NAME} does not resolve to an existing module file: \${disk_module_path}"
    return 1
  fi
  if ! disk_module_name="\$(modinfo -F name "\${disk_module_path}")"; then
    warn "cannot read the module name from \${disk_module_path}."
    return 1
  fi
  if [ "\${disk_module_name}" != "\${MODULE_NAME}" ]; then
    warn "unexpected module name in \${disk_module_path}: \${disk_module_name}"
    return 1
  fi
  if ! disk_module_vermagic="\$(modinfo -F vermagic "\${disk_module_path}")"; then
    warn "cannot read vermagic from \${disk_module_path}."
    return 1
  fi
  if [ "\${disk_module_vermagic%%[[:space:]]*}" != "\${CURRENT_KERNEL_RELEASE}" ]; then
    warn "module file \${disk_module_path} does not match kernel \${CURRENT_KERNEL_RELEASE}: \${disk_module_vermagic}"
    return 1
  fi
  return 0
}

# Route A never force-unloads the self-pinned module. This helper stages the
# freshly built module for autoload; it becomes active on the next reboot.
write_autoload_conf() {
  mkdir -p /etc/modules-load.d || return \$?
  printf '%s\n' "\${MODULE_NAME}" > "\${AUTOLOAD_CONF}" || return \$?
}

# trammel fixes a process's DVAgent identity when the process execs, so a
# dvagentd that was already running when the module came up is never accepted
# until it execs again. Only an active service is restarted: inside
# dvagent.service's own ExecStartPre the unit is still activating and dvagentd
# has not started, and the package scripts (re)start it themselves afterwards.
restart_running_dvagent() {
  if command -v systemctl >/dev/null 2>&1 && systemctl is-active --quiet dvagent.service; then
    info "restarting dvagent.service so that dvagentd runs under the freshly loaded \${MODULE_NAME}."
    if ! systemctl restart dvagent.service; then
      warn "failed to restart dvagent.service; restart it before using safe domains."
    fi
  fi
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

# DKMS also uses extra/: the path alone cannot identify a legacy static file.
warn_retained_module_path() {
  if [ -e "\${CURRENT_EXTRA_MODULE_PATH}" ] || [ -L "\${CURRENT_EXTRA_MODULE_PATH}" ]; then
    warn "leaving \${CURRENT_EXTRA_MODULE_PATH} to DKMS; file ownership cannot be determined from this path."
  fi
}

show_retry_hint() {
  warn "Install matching headers with: ${MANAGE_HEADERS_HINT}"
  warn "Retry module setup with: ${MANAGE_RETRY_HINT}"
  if [ -e "\${MAKE_LOG_PATH}" ]; then
    warn "DKMS build log: \${MAKE_LOG_PATH}"
  fi
}

ensure_dkms_added() {
  # DKMS 2/3 report absence as a successful, empty query. A failed query is
  # not absence, even if it printed a matching record before failing.
  if dkms_status="\$(dkms status -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}")"; then
    :
  else
    dkms_query_status=\$?
    [ -z "\${dkms_status}" ] || printf '%s\n' "\${dkms_status}" >&2
    warn "DKMS status query failed for \${MODULE_NAME}/\${MODULE_VERSION} (exit \${dkms_query_status})."
    return "\${dkms_query_status}"
  fi

  # Match full names/versions without interpreting them as regexes. Scan all
  # records: a healthy row must not hide another broken row for this version.
  if printf '%s\n' "\${dkms_status}" | awk -v module="\${MODULE_NAME}" -v version="\${MODULE_VERSION}" '
    function trim(value) {
      sub(/^[[:space:]]+/, "", value)
      sub(/[[:space:]]+$/, "", value)
      return value
    }
    /^[[:space:]]*$/ { next }
    {
      separator = index(\$0, ":")
      if (!separator) { invalid = 1; next }
      count = split(substr(\$0, 1, separator - 1), fields, ",")
      for (i = 1; i <= count; i++) fields[i] = trim(fields[i])
      if (index(fields[1], "/")) {
        if (split(fields[1], identity, "/") != 2) { invalid = 1; next }
        name = identity[1]
        release = identity[2]
      } else {
        if (count < 2) { invalid = 1; next }
        name = fields[1]
        release = fields[2]
      }
      state = trim(substr(\$0, separator + 1))
      if (!name || !release ||
          (state != "added" && state !~ /^(built|installed)([[:space:]]+\(.*\))?$/ &&
           state !~ /^installed-weak[[:space:]]+from[[:space:]]+[^[:space:]]+$/)) {
        invalid = 1
        next
      }
      if (name "/" release == module "/" version) registered = 1
    }
    END { if (invalid) exit 2; if (!registered) exit 1 }
  '; then
    return 0
  else
    dkms_status_result=\$?
    if [ "\${dkms_status_result}" -ne 1 ]; then
      printf '%s\n' "\${dkms_status}" >&2
      warn "DKMS status is broken or unrecognized for \${MODULE_NAME}/\${MODULE_VERSION}; repair it before retrying."
      return 1
    fi
  fi

  # Explicitly propagate failures: callers use if !, which disables errexit.
  dkms add -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" >/dev/null || return \$?
  return 0
}

# update-notifier, motd and most fleet tooling watch these.
mark_reboot_required() {
  touch /run/reboot-required 2>/dev/null || true
  printf '%s\n' "\${PKG_NAME}" >> /run/reboot-required.pkgs 2>/dev/null || true
}

# Returns non-zero whenever the running kernel ends up without a usable
# trammel: the package scripts turn that into a failed install instead of a
# "successful" one that leaves the machine unprotected (and, with the readiness
# gate in dvagentd, unusable) until someone notices.
install_current_kernel() {
  if ! command -v dkms >/dev/null 2>&1; then
    warn "dkms is not available on this system."
    show_retry_hint
    return 1
  fi

  if [ ! -d "\${DKMS_SOURCE_DIR}" ]; then
    warn "DKMS source tree is missing: \${DKMS_SOURCE_DIR}"
    return 1
  fi

  if ! ensure_dkms_added; then
    warn "failed to register \${MODULE_NAME} with DKMS."
    show_retry_hint
    return 1
  fi

  # "Load trammel at boot" is written up front, whatever happens below. The
  # previous package's postrm may just have deleted it during this upgrade,
  # and it used to be rewritten only after a successful build - so one failed
  # build left a machine that would not even try to load the module once a
  # later DKMS autoinstall (new headers, new kernel) had built it.
  write_autoload_conf || return \$?

  # Only prepare the running kernel; leave kernel-upgrade hooks to DKMS.
  # install --force may reuse a cached build for the same module version.
  # Refresh it from the currently packaged sources before replacing the .ko.
  if ! dkms build -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" -k "\${CURRENT_KERNEL_RELEASE}" --force; then
    warn "failed to build \${MODULE_NAME} for kernel \${CURRENT_KERNEL_RELEASE}."
    show_retry_hint
    return 1
  fi
  if ! dkms install -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" -k "\${CURRENT_KERNEL_RELEASE}" --force; then
    warn "failed to install \${MODULE_NAME} for kernel \${CURRENT_KERNEL_RELEASE}."
    show_retry_hint
    return 1
  fi

  if ! depmod "\${CURRENT_KERNEL_RELEASE}"; then
    warn "depmod failed for \${CURRENT_KERNEL_RELEASE} after DKMS installation."
    return 1
  fi
  if ! validate_disk_module; then
    warn "DKMS did not leave a usable module file for \${CURRENT_KERNEL_RELEASE}."
    show_retry_hint
    return 1
  fi
  warn_retained_module_path

  if module_is_loaded; then
    # Route A: a previous trammel module is still resident and self-pinned. We
    # never force-unload it, so the freshly built module is staged on disk and
    # becomes active only after the next reboot. A resident module can never be
    # replaced in place, so we always ask for a reboot when one is loaded.
    info "\${MODULE_NAME} \${MODULE_VERSION} built for \${CURRENT_KERNEL_RELEASE}, but a previous \${MODULE_NAME} module is still loaded."
    info "REBOOT REQUIRED: the running module cannot be replaced in place; reboot to activate the new \${MODULE_NAME}."
    info "Until then dv may refuse safe-domain operations (instances, import/export, whitelists, approvals): the loaded module is bound to the previous dvagentd."
    mark_reboot_required
    return 0
  fi

  # Fresh install (or first boot after activation): safe to load now.
  if ! modprobe "\${MODULE_NAME}"; then
    warn "failed to load \${MODULE_NAME} after DKMS installation."
    warn "Secure Boot is not handled automatically by this package."
    show_retry_hint
    return 1
  fi

  if ! wait_for_device; then
    warn "/dev/\${MODULE_NAME} was not created after loading the module."
    show_retry_hint
    return 1
  fi

  info "\${MODULE_NAME} is installed for \${CURRENT_KERNEL_RELEASE} and /dev/\${MODULE_NAME} is ready."
  restart_running_dvagent
}

# dvagent.service runs this before dvagentd starts. Normally trammel was loaded
# at boot from the autoload entry and there is nothing to do. When it was not -
# the running kernel was installed before this package, its headers arrived
# later, the autoload entry was lost - build it for this kernel if needed and
# load it now, instead of leaving the machine without trammel until someone
# reinstalls the package.
ensure_loaded() {
  if ! validate_disk_module; then
    if ! command -v dkms >/dev/null 2>&1 || [ ! -d "\${DKMS_SOURCE_DIR}" ]; then
      warn "\${MODULE_NAME} is not installed for \${CURRENT_KERNEL_RELEASE} and cannot be built here."
      show_retry_hint
      return 1
    fi
    if ! ensure_dkms_added; then
      warn "failed to register \${MODULE_NAME} with DKMS."
      return 1
    fi
    info "\${MODULE_NAME} has no usable module file for the running kernel \${CURRENT_KERNEL_RELEASE}; repairing it now."
    if ! dkms install -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" -k "\${CURRENT_KERNEL_RELEASE}" --force; then
      warn "failed to build or install \${MODULE_NAME} for kernel \${CURRENT_KERNEL_RELEASE}."
      show_retry_hint
      return 1
    fi
    if ! depmod "\${CURRENT_KERNEL_RELEASE}"; then
      warn "depmod failed for \${CURRENT_KERNEL_RELEASE} after DKMS repair."
      return 1
    fi
    if ! validate_disk_module; then
      warn "DKMS did not repair the module file for \${CURRENT_KERNEL_RELEASE}."
      show_retry_hint
      return 1
    fi
    write_autoload_conf || return \$?
    if module_is_loaded; then
      info "\${MODULE_NAME} is ready on disk for \${CURRENT_KERNEL_RELEASE}, but the resident module has not been replaced."
      info "REBOOT REQUIRED to activate the repaired on-disk module; the resident module is never force-unloaded."
      mark_reboot_required
      return 0
    fi
  elif module_is_loaded; then
    return 0
  fi
  if ! modprobe "\${MODULE_NAME}"; then
    warn "failed to load \${MODULE_NAME} for kernel \${CURRENT_KERNEL_RELEASE}."
    return 1
  fi
  if ! wait_for_device; then
    warn "/dev/\${MODULE_NAME} was not created after loading the module."
    return 1
  fi
  write_autoload_conf || return \$?
  info "\${MODULE_NAME} loaded for \${CURRENT_KERNEL_RELEASE}."
  restart_running_dvagent
}

remove_all() {
  cleanup_autoload_conf

  if command -v dkms >/dev/null 2>&1; then
    dkms remove -m "\${MODULE_NAME}" -v "\${MODULE_VERSION}" --all >/dev/null 2>&1 || true
  fi

  warn_retained_module_path

  if module_is_loaded; then
    # Route A: the resident module is self-pinned and cannot be force-unloaded.
    # Unowned files are retained, so removal cannot promise no future reload.
    info "\${MODULE_NAME} is still loaded and self-protected; it is left running until reboot."
    info "Check retained module files before reboot; they may still be loaded afterwards."
  fi
}

case "\${1:-}" in
  install)
    install_current_kernel
    ;;
  ensure)
    ensure_loaded
    ;;
  remove)
    remove_all
    ;;
  *)
    echo "Usage: \$(basename "\$0") <install|ensure|remove>" >&2
    exit 2
    ;;
esac
EOF

  chmod 0755 "${helper_path}"
}
