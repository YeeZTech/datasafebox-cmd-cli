#!/usr/bin/env bash
set -euo pipefail

# 把**当前工作区**的 web 端部署到本机：前端静态产物 + dvwebd 网关。
#
# 改完 webui/ 或 src/web/ 跑一次本脚本即可看到效果，不需要打 deb/rpm、不需要重装、
# 更不需要重启机器——本脚本只碰 web 端的两样产物：
#   webui/dist       -> dvwebd 的 --static-root 目录
#   bin/dvwebd       -> ${APP_DIR}/bin/dvwebd（仅当二进制真的变了才替换并重启）
# dvagentd / 内核模块 / dv CLI 一概不动。那三样改了要走 tools/reinstall_dv.sh。
#
# 与 tools/dvweb_autodeploy.sh 的分工：
#   那个是给 systemd timer 用的无人值守版本，轮询 origin/feature/dvweb，会
#   `git reset --hard` 覆盖工作区；本脚本相反——完全不碰 git，部署的就是你眼下的
#   工作区（含未提交的改动），适合开发时反复验证。两者的构建与替换步骤刻意保持一致
#   （同样的 npm 探测、同样的原子替换、同样的健康检查回滚）。
#
# 用法:
#   sudo tools/deploy_web.sh            # 前端 + 网关（网关二进制没变就不重启）
#   sudo tools/deploy_web.sh --webui    # 只重建并同步前端，完全不碰网关
#   sudo tools/deploy_web.sh --gateway  # 只重编并替换网关
#   sudo tools/deploy_web.sh --dry-run  # 只报告会做什么，不修改任何东西

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

WEBUI_DIR="${ROOT_DIR}/webui"
BUILD_DIR="${BUILD_DIR:-${ROOT_DIR}/build}"
APP_DIR="${DVWEB_APP_DIR:-/opt/datasafebox-cmd-cli}"
WEB_SERVICE="${DVWEB_SERVICE:-dvweb.service}"
NPM_BIN="${DVWEB_NPM:-}"
DSCC_DIR="${DSCC_DIR:-/root/installed}"

DO_WEBUI=1
DO_GATEWAY=1
FORCE_RESTART=0
FORCE_NPM_CI=0
DRY_RUN=0

log() { printf '[%s] %s\n' "$(date '+%F %T')" "$*"; }
warn() { printf '[%s] WARNING: %s\n' "$(date '+%F %T')" "$*" >&2; }
fail() { printf '[%s] ERROR: %s\n' "$(date '+%F %T')" "$*" >&2; exit 1; }

usage() {
  cat <<EOF
Usage: sudo $(basename "$0") [--webui|--gateway] [--restart] [--npm-ci] [--dry-run]

把当前工作区的 web 端部署到本机（前端静态产物 + dvwebd 网关），不打包、不重装。

Options:
  --webui       只部署前端静态产物（webui/dist -> 静态根目录）
  --gateway     只部署网关（重编 dvwebd，必要时替换并重启服务）
  --restart     即使 dvwebd 二进制没变也重启一次服务
  --npm-ci      强制先跑 npm ci（默认只在 node_modules 缺失或锁文件更新时跑）
  --dry-run     只报告会做什么，不构建、不部署
  -h, --help    显示本帮助

环境变量:
  DVWEB_APP_DIR  部署根目录（默认 ${APP_DIR}）
  DVWEB_SERVICE  网关 systemd 单元名（默认 ${WEB_SERVICE}）
  DVWEB_NPM      npm 可执行文件路径；不设则自动探测（含 nvm 目录）
  BUILD_DIR      cmake 构建目录（默认 ${ROOT_DIR}/build）
  DSCC_DIR       首次 cmake 配置时的 DSCC SDK 路径（默认 ${DSCC_DIR}）
EOF
}

parse_args() {
  while (($# > 0)); do
    case "$1" in
      --webui|--webui-only) DO_GATEWAY=0 ;;
      --gateway|--gateway-only) DO_WEBUI=0 ;;
      --restart) FORCE_RESTART=1 ;;
      --npm-ci) FORCE_NPM_CI=1 ;;
      --dry-run) DRY_RUN=1 ;;
      -h|--help) usage; exit 0 ;;
      *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
    shift
  done
  if (( ! DO_WEBUI )) && (( ! DO_GATEWAY )); then
    fail "--webui 与 --gateway 互斥，不能同时指定"
  fi
}

# ---- 部署目标 -------------------------------------------------------------
# 静态根与二进制路径都从**正在运行的单元**里读，而不是写死：单元被改过（换了
# --static-root）时，写死的路径会让人对着一个没人读的目录发呆。读不到再退回默认值。
resolve_targets() {
  local exec_start
  exec_start="$(systemctl show -p ExecStart --value "${WEB_SERVICE}" 2>/dev/null || true)"

  STATIC_ROOT="$(sed -n 's/.*--static-root[ =]\([^ ;]*\).*/\1/p' <<<"${exec_start}" | head -n 1)"
  STATIC_ROOT="${STATIC_ROOT:-${APP_DIR}/web}"

  DVWEBD_TARGET="$(sed -n 's/.*path=\([^ ;]*\).*/\1/p' <<<"${exec_start}" | head -n 1)"
  DVWEBD_TARGET="${DVWEBD_TARGET:-${APP_DIR}/bin/dvwebd}"
}

preflight() {
  [[ -d "${WEBUI_DIR}" ]] || fail "找不到前端目录: ${WEBUI_DIR}"
  if (( DO_WEBUI )); then
    command -v rsync >/dev/null || fail "缺少 rsync，请先安装（apt install rsync）"
  fi
  if (( DO_GATEWAY )); then
    command -v cmake >/dev/null || fail "缺少 cmake，无法重编 dvwebd；只改了前端可用 --webui"
    command -v curl >/dev/null || fail "缺少 curl，部署后无法做健康检查"
  fi
  systemctl cat "${WEB_SERVICE}" >/dev/null 2>&1 \
    || fail "本机没有 ${WEB_SERVICE}。本脚本只做增量部署，首次安装请先装包（见 BUILD.md §8）。"
  if (( ! DRY_RUN )) && [[ "${EUID}" -ne 0 ]]; then
    fail "需要 root：要写 ${STATIC_ROOT} / ${DVWEBD_TARGET} 并重启 ${WEB_SERVICE}。请用 sudo 重跑。"
  fi
}

# ---- npm 解析 -------------------------------------------------------------
# 顺序：显式指定 > PATH > nvm 最新版本。sudo 会重置 PATH，nvm 装的 node 常常就此
# 从 PATH 上消失，所以这里必须自己找一遍。
resolve_npm() {
  if [[ -n "${NPM_BIN}" ]]; then
    [[ -x "${NPM_BIN}" ]] || fail "DVWEB_NPM 指向的文件不可执行: ${NPM_BIN}"
    return 0
  fi
  if NPM_BIN="$(command -v npm 2>/dev/null)"; then
    return 0
  fi
  local candidate
  candidate="$(find "${SUDO_HOME:-${HOME:-/root}}/.nvm/versions/node" -maxdepth 2 -type f -name npm -perm -u+x 2>/dev/null \
    | sort -V | tail -n 1)"
  if [[ -z "${candidate}" ]]; then
    candidate="$(find /root/.nvm/versions/node -maxdepth 2 -type f -name npm -perm -u+x 2>/dev/null \
      | sort -V | tail -n 1)"
  fi
  [[ -n "${candidate}" ]] \
    || fail "找不到 npm（PATH 与 nvm 目录均未命中）。请设置 DVWEB_NPM 指向 npm 可执行文件。"
  NPM_BIN="${candidate}"
}

# 锁文件比 node_modules 新（或压根没装过）才装依赖。只改样式的常见情况下完全不碰
# 网络，构建快且不受 npm registry 可达性影响。
needs_npm_ci() {
  (( FORCE_NPM_CI )) && return 0
  [[ -d "${WEBUI_DIR}/node_modules" ]] || return 0
  [[ "${WEBUI_DIR}/package-lock.json" -nt "${WEBUI_DIR}/node_modules" ]] && return 0
  return 1
}

# ---- 前端 -----------------------------------------------------------------
build_webui() {
  resolve_npm
  log "使用 npm: ${NPM_BIN}"
  if needs_npm_ci; then
    log "安装前端依赖 (npm ci)"
    (cd "${WEBUI_DIR}" && "${NPM_BIN}" ci) || fail "npm ci 失败"
  else
    log "依赖未变化，跳过 npm ci"
  fi

  # npm run build = tsc --noEmit && vite build，类型错误会让它非零退出。
  # 这里失败就直接退出：线上保持旧产物，别把一个编译不过的版本推上去。
  log "构建前端 (npm run build)"
  (cd "${WEBUI_DIR}" && "${NPM_BIN}" run build) || fail "前端构建失败（tsc 类型错误或 vite 报错），线上保持原样"
  [[ -f "${WEBUI_DIR}/dist/index.html" ]] || fail "构建结束但缺少 ${WEBUI_DIR}/dist/index.html"
}

deploy_webui() {
  # 只留一份备份，出问题可以 rsync -a --delete "${STATIC_ROOT}.prev/" "${STATIC_ROOT}/" 回滚。
  if [[ -d "${STATIC_ROOT}" ]]; then
    rm -rf "${STATIC_ROOT}.prev"
    cp -a "${STATIC_ROOT}" "${STATIC_ROOT}.prev"
  fi
  mkdir -p "${STATIC_ROOT}"
  rsync -a --delete "${WEBUI_DIR}/dist/" "${STATIC_ROOT}/" || fail "同步前端产物到 ${STATIC_ROOT} 失败"

  # dvwebd 以 dvweb 用户运行，产物必须对它可读。与 tools/lib/pkg_stage.sh
  # stage_webui_payload 的既有约定保持一致。
  find "${STATIC_ROOT}" -type f -exec chmod 0644 {} +
  find "${STATIC_ROOT}" -type d -exec chmod 0755 {} +
  log "前端已部署到 ${STATIC_ROOT}"

  # 静态文件是 httplib 按请求读盘的（见 src/web/web_server.cpp 的 set_mount_point），
  # 换了文件立刻生效，不必重启网关。
}

# ---- 网关 -----------------------------------------------------------------
build_dvwebd() {
  if [[ ! -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
    log "${BUILD_DIR} 未配置，先跑 cmake configure (DSCC_DIR=${DSCC_DIR})"
    cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" \
      -DCMAKE_BUILD_TYPE=Release -DDSCC_DIR="${DSCC_DIR}" \
      || fail "cmake configure 失败"
  fi
  log "重编 dvwebd"
  cmake --build "${BUILD_DIR}" --target dvwebd -j"$(nproc)" || fail "dvwebd 编译失败，线上保持原样"
  [[ -x "${ROOT_DIR}/bin/dvwebd" ]] || fail "编译结束但缺少 ${ROOT_DIR}/bin/dvwebd"
}

# 健康检查用的 URL。端口与 TLS 都要从 dvwebd 自己的 config.ini 读：配了
# tls_cert/tls_key 时网关只讲 HTTPS，用 http:// 探活会失败并触发一次假回滚。
# 路径规则见 src/bridge/app_paths.cpp：$DV_DATA_DIR 或 $HOME/.local/share/dv。
dvwebd_health_url() {
  local home_dir port="" tls=""
  home_dir="$(systemctl show -p Environment --value "${WEB_SERVICE}" 2>/dev/null \
    | tr ' ' '\n' | sed -n 's/^HOME=//p' | tail -n 1)"
  home_dir="${home_dir:-/var/lib/dvweb}"
  local config="${home_dir}/.local/share/dv/config.ini"
  if [[ -f "${config}" ]]; then
    # 只认 [web] 节里的键，避免误读别的节的同名项。
    port="$(awk -F= '
      /^\[/ { in_web = ($0 ~ /^\[web\]/); next }
      in_web && $1 ~ /^[[:space:]]*port[[:space:]]*$/ { gsub(/[[:space:]]/, "", $2); print $2 }
    ' "${config}" | tail -n 1)"
    tls="$(awk -F= '
      /^\[/ { in_web = ($0 ~ /^\[web\]/); next }
      in_web && $1 ~ /^[[:space:]]*tls_cert[[:space:]]*$/ { gsub(/[[:space:]]/, "", $2); print $2 }
    ' "${config}" | tail -n 1)"
  fi
  # 无论监听哪个地址，探活始终走回环：网关必然在本机可达，也不受防火墙影响。
  printf '%s://127.0.0.1:%s\n' "$([[ -n "${tls}" ]] && echo https || echo http)" "${port:-8080}"
}

deploy_dvwebd() {
  local staged="${DVWEBD_TARGET}.new"
  local backup="${DVWEBD_TARGET}.prev"

  if [[ -f "${DVWEBD_TARGET}" ]] && cmp -s "${ROOT_DIR}/bin/dvwebd" "${DVWEBD_TARGET}"; then
    if (( ! FORCE_RESTART )); then
      log "dvwebd 二进制与线上一致，跳过替换与重启（要强制重启加 --restart）"
      return 0
    fi
    log "dvwebd 二进制与线上一致，但按 --restart 仍重启一次"
  fi

  # 注意别写成 `[[ -f x ]] && cp ...`：目标不存在时该复合语句整体返回非零，
  # 在 set -e 下会直接把脚本带走。
  if [[ -f "${DVWEBD_TARGET}" ]]; then
    cp -a "${DVWEBD_TARGET}" "${backup}"
  fi
  mkdir -p "$(dirname "${DVWEBD_TARGET}")"
  install -m 0755 "${ROOT_DIR}/bin/dvwebd" "${staged}"
  # 用 rename 覆盖而不是直接写：原子，且能避开正在运行的二进制的 ETXTBSY。
  mv -f "${staged}" "${DVWEBD_TARGET}"

  # dvwebd 关停前会先置 StreamGate 的关停标志，挂着的 SSE 长连接在下一次心跳
  # （2s 内）就会主动松手，因此 httplib 的 stop() 不再被它们拖住。
  # 若这里又开始出现分钟级的等待，多半是某条长连接的收摊路径漏了关停标志检查。
  log "重启 ${WEB_SERVICE}"
  systemctl restart "${WEB_SERVICE}" || fail "重启 ${WEB_SERVICE} 失败，详情见 journalctl -u ${WEB_SERVICE}"

  local url="$(dvwebd_health_url)/api/healthz"
  # 几个要点：
  #   -k        部署常用自签名证书；
  #   --noproxy 机器上若设了 http(s)_proxy，探活会被代理劫持而失败，进而误判成
  #             "新版本起不来"并回滚一个其实好好的二进制；
  #   不判 HTTP 状态码，只要求"能拿到一个响应"——/api/healthz 在 dvagentd 不可达时
  #   会返回 5xx，但那说明网关本身已经起来并在服务，不该因此回滚。
  # 给 20 次机会（约 20 秒）。宁可多等也别误判：回滚一个其实好好的二进制，
  # 比多等十几秒难查得多。
  local i code
  for i in $(seq 1 20); do
    if systemctl is-active --quiet "${WEB_SERVICE}"; then
      code="$(curl -s -m 3 -k --noproxy '*' -o /dev/null -w '%{http_code}' "${url}" 2>/dev/null || true)"
      if [[ -n "${code}" && "${code}" != "000" ]]; then
        log "健康检查通过 (${url} -> HTTP ${code})"
        rm -f "${backup}"
        return 0
      fi
    fi
    sleep 1
  done

  # 起不来就把上一版换回去，别在机器上留一个打不开的网关。
  if [[ -f "${backup}" ]]; then
    warn "新 dvwebd 健康检查未通过，回滚到上一版本"
    mv -f "${backup}" "${DVWEBD_TARGET}"
    systemctl restart "${WEB_SERVICE}" || true
  fi
  fail "新 dvwebd 启动或健康检查失败（${url}），已回滚。详情见 journalctl -u ${WEB_SERVICE}"
}

main() {
  parse_args "$@"
  resolve_targets
  preflight

  log "工作区: ${ROOT_DIR}"
  log "计划: webui=$(( DO_WEBUI )) -> ${STATIC_ROOT}; gateway=$(( DO_GATEWAY )) -> ${DVWEBD_TARGET}"
  if (( DRY_RUN )); then
    log "--dry-run: 到此为止，未修改任何内容"
    exit 0
  fi

  if (( DO_WEBUI )); then
    build_webui
    deploy_webui
  fi
  if (( DO_GATEWAY )); then
    build_dvwebd
    deploy_dvwebd
  fi

  log "部署完成。浏览器访问 $(dvwebd_health_url)/ ——前端换了文件但 index.html 不带哈希，"
  log "如果页面还是旧的，硬刷新一次（Ctrl+Shift+R）。"
}

main "$@"
