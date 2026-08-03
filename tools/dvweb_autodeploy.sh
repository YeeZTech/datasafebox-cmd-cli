#!/usr/bin/env bash
set -euo pipefail

# 轮询 feature/dvweb 分支并在本机完成部署。
#
# 场景：该分支交由产品经理维护，他改完 UI 样式就提交；本脚本由 systemd timer
# 定期拉起，发现新提交即构建并部署，让他提交后很快能在浏览器上看到效果。
#
# "部署"对不同改动含义不同，故按改动路径分层（见 classify_changes）：
#   webui/**                        -> 只重建前端静态产物
#   src/web/**、CMakeLists.txt 等    -> 额外重编 dvwebd 并重启网关
#   docs/**、*.md 等                 -> 与部署无关，忽略
#   其余（dvagentd/内核模块/CLI）     -> 拒绝自动部署，留给人工走 reinstall_dv.sh
# 最后一档刻意"全有或全无"：一个提交同时碰了 webui 与 daemon 时不做半吊子部署，
# 那会让线上代码与二进制不一致，比不部署更难排查。
#
# 注意本脚本会 `git reset --hard` 到远端分支，会覆盖工作区。开发期在本地反复验证请用
# tools/deploy_web.sh —— 那个不碰 git，部署的就是当前工作区（见 BUILD.md §9）。

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

REPO_DIR="${DVWEB_REPO_DIR:-${ROOT_DIR}}"
BRANCH="${DVWEB_BRANCH:-feature/dvweb}"
APP_DIR="${DVWEB_APP_DIR:-/opt/datasafebox-cmd-cli}"
STATE_DIR="${DVWEB_STATE_DIR:-/var/lib/dvweb-autodeploy}"
NOTIFY_CMD="${DVWEB_NOTIFY_CMD:-}"
DSCC_DIR="${DSCC_DIR:-/root/installed}"
NPM_BIN="${DVWEB_NPM:-}"
WEB_SERVICE="${DVWEB_SERVICE:-dvweb.service}"
UNIT_DIR="${DVWEB_UNIT_DIR:-/lib/systemd/system}"

STATE_FILE="${STATE_DIR}/state"
LOCK_FILE="${STATE_DIR}/lock"

DRY_RUN=0
FORCE=0
INSTALL_TIMER=0

log() { printf '[%s] %s\n' "$(date '+%F %T')" "$*"; }
warn() { printf '[%s] WARNING: %s\n' "$(date '+%F %T')" "$*" >&2; }

# 失败统一走这里：先把摘要交给可选的通知命令，再退出。这样产品经理构建挂了
# 不至于只有服务器日志里躺着一条没人看的记录。
fail() {
  printf '[%s] ERROR: %s\n' "$(date '+%F %T')" "$*" >&2
  if [[ -n "${NOTIFY_CMD}" ]]; then
    "${NOTIFY_CMD}" "dvweb-autodeploy 失败: $*" || true
  fi
  exit 1
}

usage() {
  cat <<EOF
Usage: $(basename "$0") [--once] [--dry-run] [--force] [--install-timer]

轮询 ${BRANCH} 分支，发现新提交则拉取并在本机部署。

Options:
  --once            检查一次后退出（systemd timer 使用；也是默认行为）
  --dry-run         只报告会做什么，不修改工作区、不构建、不部署
  --force           忽略"已部署 SHA"比对，强制重新构建部署一次
  --install-timer   把 packaging/ 下的 service+timer 装到 /etc/systemd/system 并启用
  -h, --help        显示本帮助

环境变量:
  DVWEB_REPO_DIR    git 工作目录（默认 ${ROOT_DIR}）
  DVWEB_BRANCH      监听的分支（默认 feature/dvweb）
  DVWEB_APP_DIR     部署目标（默认 /opt/datasafebox-cmd-cli）
  DVWEB_STATE_DIR   状态与锁目录（默认 /var/lib/dvweb-autodeploy）
  DVWEB_NPM         npm 可执行文件路径；不设则自动探测（含 nvm 目录）
  DVWEB_SERVICE     网关 systemd 单元名（默认 dvweb.service）
  DVWEB_UNIT_DIR    单元文件安装目录（默认 /lib/systemd/system）
  DSCC_DIR          首次 cmake 配置时的 DSCC SDK 路径（默认 /root/installed）
  DVWEB_NOTIFY_CMD  失败时调用的通知命令，摘要作为第一个参数
EOF
}

parse_args() {
  while (($# > 0)); do
    case "$1" in
      --once) ;;  # 默认行为，接受该参数只为让 systemd 单元里的意图更直白
      --dry-run) DRY_RUN=1 ;;
      --force) FORCE=1 ;;
      --install-timer) INSTALL_TIMER=1 ;;
      -h|--help) usage; exit 0 ;;
      *) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
    esac
    shift
  done
}

# ---- npm 解析 -------------------------------------------------------------
# systemd 的 PATH 里没有 nvm，必须自己找。顺序：显式指定 > PATH > nvm 最新版本。
resolve_npm() {
  if [[ -n "${NPM_BIN}" ]]; then
    [[ -x "${NPM_BIN}" ]] || fail "DVWEB_NPM 指向的文件不可执行: ${NPM_BIN}"
    return 0
  fi
  if NPM_BIN="$(command -v npm 2>/dev/null)"; then
    return 0
  fi
  # nvm 的目录名形如 v22.23.1，用 version sort 取最大的一个。
  local candidate
  candidate="$(find "${HOME:-/root}/.nvm/versions/node" -maxdepth 2 -type f -name npm -perm -u+x 2>/dev/null \
    | sort -V | tail -n 1)"
  if [[ -n "${candidate}" ]]; then
    NPM_BIN="${candidate}"
    return 0
  fi
  fail "找不到 npm（PATH 与 nvm 目录均未命中）。请设置 DVWEB_NPM 指向 npm 可执行文件。"
}

# ---- 状态文件 -------------------------------------------------------------
# 记录的是"上次成功部署的 SHA"而非 HEAD：构建失败的提交下一轮会自动重试，
# 而不是被当成已处理而永久跳过。
read_last_deployed_sha() {
  [[ -f "${STATE_FILE}" ]] || return 0
  sed -n 's/^last_deployed_sha=//p' "${STATE_FILE}" | tail -n 1
}

write_last_deployed_sha() {
  mkdir -p "${STATE_DIR}"
  printf 'last_deployed_sha=%s\ndeployed_at=%s\n' "$1" "$(date '+%F %T')" > "${STATE_FILE}"
}

# ---- 改动分类 -------------------------------------------------------------
NEED_WEBUI=0
NEED_DVWEBD=0
NEED_NPM_CI=0
REJECTED_PATHS=""

classify_changes() {
  local path
  while IFS= read -r path; do
    [[ -n "${path}" ]] || continue
    case "${path}" in
      webui/package-lock.json|webui/package.json)
        NEED_WEBUI=1
        NEED_NPM_CI=1
        ;;
      webui/*)
        NEED_WEBUI=1
        ;;
      # dvwebd 自身的源码与其编译期依赖。packaging/dvweb.service 也算：改了单元
      # 文件同样需要重装+重启才生效。
      src/web/*|third_party/*|CMakeLists.txt|packaging/dvweb.service)
        NEED_DVWEBD=1
        ;;
      # 对部署产物没有任何影响的路径。单独列出来是为了不让一次顺手的 README
      # 改动把整个 UI 部署卡住 —— 那种拒绝对产品经理来说完全无从理解。
      # 本脚本自身与配套 systemd 单元也归在这里：改它们不该阻塞 webui 部署，
      # 且工作区仍会走下面的 git reset --hard 同步到最新内容（见 run_once）。
      docs/*|*.md|.gitignore|*/.gitignore|.github/*|LICENSE|tools/dvweb_autodeploy.sh|packaging/dvweb-autodeploy.service|packaging/dvweb-autodeploy.timer)
        ;;
      # src/bridge、src/config 等虽然也编进 dvwebd，但同时编进 dv/dvagentd，
      # 只换 dvwebd 会造成版本分叉，故一律归入拒绝档。
      *)
        REJECTED_PATHS+="  ${path}"$'\n'
        ;;
    esac
  done
}

# ---- 前端构建与部署 -------------------------------------------------------
build_webui() {
  local webui_dir="${REPO_DIR}/webui"
  resolve_npm
  log "使用 npm: ${NPM_BIN}"

  # 只在锁文件变化或 node_modules 缺失时装依赖。产品经理只改样式的常见情况下
  # 完全不碰网络，构建快且不受 npm registry 可达性影响。
  if (( NEED_NPM_CI )) || [[ ! -d "${webui_dir}/node_modules" ]]; then
    log "安装前端依赖 (npm ci)"
    (cd "${webui_dir}" && "${NPM_BIN}" ci) || fail "npm ci 失败"
  else
    log "依赖未变化，跳过 npm ci"
  fi

  # npm run build = tsc -b && vite build，类型错误会让它非零退出。
  # 这里失败就直接 fail：不更新状态文件，线上保持旧产物，下一轮自动重试。
  log "构建前端 (npm run build)"
  (cd "${webui_dir}" && "${NPM_BIN}" run build) || fail "前端构建失败（tsc 类型错误或 vite 报错），线上保持原样"

  [[ -f "${webui_dir}/dist/index.html" ]] || fail "构建结束但缺少 ${webui_dir}/dist/index.html"
}

deploy_webui() {
  local dist="${REPO_DIR}/webui/dist"
  local target="${APP_DIR}/web"

  # 只留一份备份，出问题时可以手工 rsync 回去。
  if [[ -d "${target}" ]]; then
    rm -rf "${target}.prev"
    cp -a "${target}" "${target}.prev"
  fi
  mkdir -p "${target}"
  rsync -a --delete "${dist}/" "${target}/" || fail "同步前端产物到 ${target} 失败"

  # 与 build_deb.sh stage_webui_payload 的既有约定保持一致。
  find "${target}" -type f -exec chmod 0644 {} +
  find "${target}" -type d -exec chmod 0755 {} +
  log "前端已部署到 ${target}"
}

# ---- dvwebd 重编与替换 ----------------------------------------------------
build_dvwebd() {
  local build_dir="${REPO_DIR}/build"
  if [[ ! -f "${build_dir}/CMakeCache.txt" ]]; then
    log "build/ 未配置，先跑 cmake configure (DSCC_DIR=${DSCC_DIR})"
    cmake -S "${REPO_DIR}" -B "${build_dir}" \
      -DCMAKE_BUILD_TYPE=Release -DDSCC_DIR="${DSCC_DIR}" \
      || fail "cmake configure 失败"
  fi
  log "重编 dvwebd"
  cmake --build "${build_dir}" --target dvwebd -j"$(nproc)" || fail "dvwebd 编译失败，线上保持原样"
  [[ -x "${REPO_DIR}/bin/dvwebd" ]] || fail "编译结束但缺少 ${REPO_DIR}/bin/dvwebd"
}

# 拼出健康检查用的 URL。端口与 TLS 都要从 dvwebd 自己的 config.ini 读：配了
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
  printf '%s://127.0.0.1:%s/api/healthz\n' "$([[ -n "${tls}" ]] && echo https || echo http)" "${port:-8080}"
}

deploy_dvwebd() {
  local target="${APP_DIR}/bin/dvwebd"
  local staged="${APP_DIR}/bin/.dvwebd.new"
  local backup="${APP_DIR}/bin/.dvwebd.prev"

  # 单元文件若在本次改动里变了，先同步过去再重启，否则新参数不生效。
  if [[ -f "${REPO_DIR}/packaging/${WEB_SERVICE}" && -d "${UNIT_DIR}" ]]; then
    install -m 0644 "${REPO_DIR}/packaging/${WEB_SERVICE}" "${UNIT_DIR}/${WEB_SERVICE}"
    systemctl daemon-reload || true
  fi

  # 注意别写成 `[[ -f x ]] && cp ...`：首次部署时目标不存在，该复合语句整体返回
  # 非零，在 set -e 下会直接把脚本带走。
  if [[ -f "${target}" ]]; then
    cp -a "${target}" "${backup}"
  fi
  mkdir -p "${APP_DIR}/bin"
  install -m 0755 "${REPO_DIR}/bin/dvwebd" "${staged}"
  # 用 rename 覆盖而不是直接写：原子，且能避开正在运行的二进制的 ETXTBSY。
  mv -f "${staged}" "${target}"

  log "重启 ${WEB_SERVICE}"
  systemctl restart "${WEB_SERVICE}" || fail "重启 ${WEB_SERVICE} 失败"

  local url
  url="$(dvwebd_health_url)"
  # 给服务一点起身时间再探活。几个要点：
  #   -k        部署常用自签名证书；
  #   --noproxy 机器上若设了 http(s)_proxy，探活会被代理劫持而失败，进而误判成
  #             "新版本起不来"并回滚一个其实好好的二进制；
  #   不判 HTTP 状态码，只要求"能拿到一个响应"——/api/healthz 在 dvagentd 不可达
  #   时会返回 5xx，但那说明网关本身已经起来并在服务，不该因此回滚 dvwebd。
  local i code
  for i in 1 2 3 4 5 6 7 8 9 10; do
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

  # 起不来就把上一版换回去，别在服务器上留一个打不开的网关。
  if [[ -f "${backup}" ]]; then
    warn "新 dvwebd 健康检查未通过，回滚到上一版本"
    mv -f "${backup}" "${target}"
    systemctl restart "${WEB_SERVICE}" || true
  fi
  fail "新 dvwebd 启动或健康检查失败（${url}），已回滚。详情见 journalctl -u ${WEB_SERVICE}"
}

# ---- systemd 单元安装 -----------------------------------------------------
install_timer() {
  local src="${ROOT_DIR}/packaging"
  for unit in dvweb-autodeploy.service dvweb-autodeploy.timer; do
    [[ -f "${src}/${unit}" ]] || fail "缺少单元文件: ${src}/${unit}"
    install -m 0644 "${src}/${unit}" "/etc/systemd/system/${unit}"
  done
  systemctl daemon-reload
  systemctl enable --now dvweb-autodeploy.timer
  log "已安装并启用 dvweb-autodeploy.timer"
  systemctl list-timers dvweb-autodeploy.timer --no-pager || true
}

# ---- 主流程 ---------------------------------------------------------------
run_once() {
  cd "${REPO_DIR}" || fail "工作目录不存在: ${REPO_DIR}"
  git rev-parse --git-dir >/dev/null 2>&1 || fail "不是 git 仓库: ${REPO_DIR}"

  # 无人值守：宁可报错也不要卡在凭据输入上。
  export GIT_TERMINAL_PROMPT=0
  log "拉取 origin/${BRANCH}"
  git fetch --quiet origin "+refs/heads/${BRANCH}:refs/remotes/origin/${BRANCH}" \
    || fail "git fetch 失败。私有仓库请确认已配置 SSH 部署密钥（见脚本头部说明）"

  local remote_sha last_sha
  remote_sha="$(git rev-parse "refs/remotes/origin/${BRANCH}")"
  last_sha="$(read_last_deployed_sha || true)"

  if [[ "${remote_sha}" == "${last_sha}" ]] && (( ! FORCE )); then
    log "无新提交（${remote_sha:0:8}），退出"
    return 0
  fi
  log "发现新提交: ${last_sha:0:8}..${remote_sha:0:8}"

  # 分类。以下三种情况无从 diff（或不该 diff），一律按"全部命中"处理，把前端和
  # dvwebd 都构建一遍：首次运行没有基线；基线对象已不在本地（force-push 后被
  # 丢弃）；显式 --force —— 此时 diff 往往是空的，若还按 diff 走就什么都不会做，
  # 与"强制重新部署一次"的意图正好相反。
  if (( FORCE )); then
    log "--force: 按全量部署处理"
    NEED_WEBUI=1
    NEED_DVWEBD=1
  elif [[ -n "${last_sha}" ]] && git cat-file -e "${last_sha}^{commit}" 2>/dev/null; then
    classify_changes < <(git diff --name-only "${last_sha}" "${remote_sha}")
  else
    log "无可比对的基线提交，按全量部署处理"
    NEED_WEBUI=1
    NEED_DVWEBD=1
    NEED_NPM_CI=1
  fi

  if [[ -n "${REJECTED_PATHS}" ]]; then
    fail "本次提交改到了不适合无人值守部署的路径，已跳过整次部署（未做任何改动）:
${REJECTED_PATHS}这些改动涉及 dvagentd / 内核模块 / CLI，请人工执行 tools/reinstall_dv.sh。"
  fi

  log "计划: webui=$(( NEED_WEBUI )) dvwebd=$(( NEED_DVWEBD )) npm_ci=$(( NEED_NPM_CI ))"
  if (( DRY_RUN )); then
    log "--dry-run: 到此为止，未修改任何内容"
    return 0
  fi

  # 校验放在这里而不是更早：没有新提交时不该因为工作区脏就报错刷屏。
  local current_branch
  current_branch="$(git rev-parse --abbrev-ref HEAD)"
  [[ "${current_branch}" == "${BRANCH}" ]] \
    || fail "当前分支是 ${current_branch}，不是 ${BRANCH}；拒绝在其他分支上 reset"
  # 只看跟踪文件：仓库里常驻 docs/、trammel_lkm/ 等未跟踪目录，
  # 若把未跟踪文件算作脏，脚本会永远拒绝部署。
  git diff --quiet HEAD \
    || fail "工作区有未提交的改动，拒绝 reset --hard（避免抄掉本地代码）。请先提交或清理。"

  # 即使本次改动不需要构建任何东西（比如只碰了 docs/ 或本脚本自己），也要把
  # 工作区同步到最新 —— 否则那类"被忽略"的路径永远不会真正落到磁盘上，
  # 下次改动 webui 时它们仍会出现在 diff 里、需要重新判断一遍。
  log "重置到 origin/${BRANCH}"
  git reset --hard --quiet "${remote_sha}" || fail "git reset 失败"

  if (( ! NEED_WEBUI )) && (( ! NEED_DVWEBD )); then
    log "改动不涉及任何需部署的产物，工作区已同步，不触发构建"
    write_last_deployed_sha "${remote_sha}"
    return 0
  fi

  if (( NEED_WEBUI )); then
    build_webui
    deploy_webui
  fi
  if (( NEED_DVWEBD )); then
    build_dvwebd
    deploy_dvwebd
  elif (( NEED_WEBUI )); then
    # 纯静态更新其实不重启也能生效（httplib 按请求读盘），重启只是求个干净。
    # cookie 密钥是落盘持久化的，重启不会把正在用的人踢下线。
    systemctl restart "${WEB_SERVICE}" || warn "重启 ${WEB_SERVICE} 失败，静态产物已更新"
  fi

  write_last_deployed_sha "${remote_sha}"
  log "部署完成: ${remote_sha}"
}

main() {
  parse_args "$@"

  if (( INSTALL_TIMER )); then
    install_timer
    exit 0
  fi

  mkdir -p "${STATE_DIR}"
  # 上一轮构建没跑完就被 timer 再次拉起时，直接退出而不是排队堆积。
  exec 9>"${LOCK_FILE}"
  if ! flock -n 9; then
    log "已有一个部署在跑，本轮跳过"
    exit 0
  fi

  run_once
}

main "$@"
