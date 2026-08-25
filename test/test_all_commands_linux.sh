#!/usr/bin/env bash
set -u
set -o pipefail

# Linux one-account command coverage test script for dv CLI.
# Usage:
#   bash test/test_all_commands_linux.sh
# Optional env:
#   DV_BIN=/path/to/dv
#   DISK_PATH_1=/dev/sdb1
#   DISK_PATH_2=/dev/sdb2
#   DV_AUTH_CODE=<oauth_code>   # used only when not logged in
#   DV_TEST_ARREARS_RESULT_CODE=<code>  # optional override used by dv arrears precheck mock
#   DV_TEST_ARREARS_RESULT_DESC=<desc>  # optional override used by dv arrears precheck mock
#   STRICT=1                    # exit non-zero if any covered command fails
#   KEEP_TEST_ARTIFACTS=1       # keep temp files
#   DV_TEST_SENTRY_DSN=<dsn>    # override the built-in Sentry DSN for this run;
#                               # left empty (the default below) it disables
#                               # reporting, so a coverage run that deliberately
#                               # fails commands does not flood the Issues list

TOTAL=0
FAILED=0
LOG_FILE="${LOG_FILE:-/tmp/dv_all_commands_linux_$(date +%s).log}"
STRICT="${STRICT:-0}"
KEEP_TEST_ARTIFACTS="${KEEP_TEST_ARTIFACTS:-0}"
export DV_TEST_SENTRY_DSN="${DV_TEST_SENTRY_DSN-}"

if [[ -n "${DV_BIN:-}" ]]; then
  DV="$DV_BIN"
elif [[ -x "./bin/dv" ]]; then
  DV="./bin/dv"
else
  DV="$(command -v dv 2>/dev/null || true)"
fi

if [[ -z "$DV" || ! -x "$DV" ]]; then
  echo "[FATAL] dv binary not found. Set DV_BIN or build ./bin/dv first." | tee -a "$LOG_FILE"
  exit 1
fi

WORK_DIR="$(mktemp -d /tmp/dv-linux-test.XXXXXX)"
TEST_FILE="$WORK_DIR/plain.txt"
EXPORT_FILE="/bin/ls"
SEALED_OUT="$WORK_DIR/plain.txt.sealed"
IMPORTED_FILE="$WORK_DIR/import_me.txt"
echo "dv linux command coverage test $(date '+%F %T')" > "$TEST_FILE"
echo "import payload $(date '+%F %T')" > "$IMPORTED_FILE"

cleanup() {
  if [[ "$KEEP_TEST_ARTIFACTS" != "1" ]]; then
    rm -rf "$WORK_DIR"
  fi
}
trap cleanup EXIT

log() {
  echo "$*" | tee -a "$LOG_FILE"
}

section() {
  log ""
  log "========== $* =========="
}

run_cmd() {
  local mode="$1"
  shift
  local cmd="$*"
  TOTAL=$((TOTAL + 1))
  local case_id
  printf -v case_id "%03d" "$TOTAL"
  log ""
  log "[RUN][#${case_id}][$mode] $cmd"
  bash -lc "$cmd" 2>&1 | tee -a "$LOG_FILE"
  local rc=${PIPESTATUS[0]}
  if [[ $rc -ne 0 ]]; then
    log "[FAIL][#${case_id}][$mode] rc=$rc"
    FAILED=$((FAILED + 1))
  else
    log "[OK][#${case_id}][$mode]"
  fi
  return 0
}

run_cmd_expect_rc() {
  local expected_rc="$1"
  shift
  local mode="$1"
  shift
  local cmd="$*"
  TOTAL=$((TOTAL + 1))
  local case_id
  printf -v case_id "%03d" "$TOTAL"
  log ""
  log "[RUN][#${case_id}][$mode][expect=$expected_rc] $cmd"
  bash -lc "$cmd" 2>&1 | tee -a "$LOG_FILE"
  local rc=${PIPESTATUS[0]}
  if [[ $rc -ne $expected_rc ]]; then
    log "[FAIL][#${case_id}][$mode] rc=$rc expected=$expected_rc"
    FAILED=$((FAILED + 1))
  else
    log "[OK][#${case_id}][$mode] rc=$rc"
  fi
  return 0
}

extract_current_user() {
  local out
  out="$("$DV" auth whoami 2>&1 || true)"
  echo "$out" | tee -a "$LOG_FILE" >/dev/null
  echo "$out" | sed -n 's/^认证用户ID: //p' | head -n1
}

ensure_logged_in() {
  local user
  user="$(extract_current_user)"
  if [[ -n "$user" ]]; then
    log "[INFO] 当前登录用户: $user"
    return 0
  fi

  if [[ -n "${DV_AUTH_CODE:-}" ]]; then
    log "[INFO] 使用 DV_AUTH_CODE 尝试自动登录..."
    printf '%s\n' "$DV_AUTH_CODE" | "$DV" auth login 2>&1 | tee -a "$LOG_FILE"
  else
    log "[INFO] 当前未登录，开始交互式执行: $DV auth login"
    "$DV" auth login 2>&1 | tee -a "$LOG_FILE"
  fi

  user="$(extract_current_user)"
  if [[ -z "$user" ]]; then
    log "[FATAL] 登录失败。请检查授权码或账号状态。"
    exit 1
  fi
  log "[INFO] 登录成功，用户: $user"
}

extract_export_id() {
  local out
  out="$("$DV" audit list --type export --domain "$DOMAIN_NAME" 2>/dev/null || true)"
  echo "$out" | tee -a "$LOG_FILE" >/dev/null
  echo "$out" | grep -oE 'A[0-9]{10,}' | head -n1
}

extract_export_file_code() {
  local out
  out="$("$DV" audit list --type export --domain "$DOMAIN_NAME" 2>/dev/null || true)"
  echo "$out" | tee -a "$LOG_FILE" >/dev/null
  echo "$out" | grep -oE 'F[0-9]{10,}' | head -n1
}

extract_message_id() {
  local out
  out="$("$DV" message list --page 1 --size 20 2>/dev/null || true)"
  echo "$out" | tee -a "$LOG_FILE" >/dev/null
  echo "$out" | grep -oE 'msg_[A-Za-z0-9_]+' | head -n1
}

section "Init"
log "[INFO] DV binary: $DV"
log "[INFO] Log file : $LOG_FILE"

ensure_logged_in
CURRENT_USER="$(extract_current_user)"
if [[ -z "$CURRENT_USER" ]]; then
  log "[FATAL] 无法读取当前登录用户。"
  exit 1
fi

section "Arrears Guard Smoke"
run_cmd COVER "DV_TEST_ARREARS_RESULT_CODE=602 \"$DV\" --version"
run_cmd COVER "DV_TEST_ARREARS_RESULT_CODE=602 \"$DV\" auth whoami"
run_cmd COVER "DV_TEST_ARREARS_RESULT_CODE=200 \"$DV\" db list-tables"
run_cmd_expect_rc 1 EXPECT_BLOCK "DV_TEST_ARREARS_RESULT_CODE=602 \"$DV\" db list-tables"

RAND_SUFFIX="$(date +%s)"
DOMAIN_NAME="LinuxDomain_${RAND_SUFFIX}"
INSTANCE_NAME_APPROVE="LinuxInstanceA_${RAND_SUFFIX}"
INSTANCE_NAME_REJECT="LinuxInstanceB_${RAND_SUFFIX}"
DISK_PATH_1="${DISK_PATH_1:-/mnt/sdb1}"
DISK_PATH_2="${DISK_PATH_2:-/mnt/sdb2}"
EXPORT_REASON="LinuxExport_${RAND_SUFFIX}"

section "Global & Group Help"
run_cmd COVER "\"$DV\" --help"
run_cmd COVER "\"$DV\" auth --help"
run_cmd COVER "\"$DV\" domain --help"
run_cmd COVER "\"$DV\" instance --help"
run_cmd COVER "\"$DV\" audit --help"
run_cmd COVER "\"$DV\" message --help"

section "Auth Commands"
run_cmd COVER "\"$DV\" auth login"
run_cmd COVER "\"$DV\" auth whoami"

section "Domain Commands"
run_cmd COVER "\"$DV\" domain create -n \"$DOMAIN_NAME\" --payer 创建者 --desc \"linux覆盖测试域\" --users \"zucker\""
run_cmd COVER "\"$DV\" domain list"
run_cmd COVER "\"$DV\" domain list --status running"
run_cmd COVER "\"$DV\" domain list --format json"
run_cmd COVER "\"$DV\" domain show \"$DOMAIN_NAME\""
run_cmd COVER "\"$DV\" domain show \"$DOMAIN_NAME\" --section info"
run_cmd COVER "\"$DV\" domain show \"$DOMAIN_NAME\" --section users"
run_cmd COVER "\"$DV\" domain show \"$DOMAIN_NAME\" --section whitelist"
run_cmd COVER "\"$DV\" domain show \"$DOMAIN_NAME\" --section exports"
run_cmd COVER "\"$DV\" domain update \"$DOMAIN_NAME\" --desc \"linux更新后的描述\""
run_cmd COVER "\"$DV\" domain add-user \"$DOMAIN_NAME\" -u \"Xuepeng\""
run_cmd COVER "\"$DV\" domain remove-user \"$DOMAIN_NAME\" -u \"Xuepeng\""
run_cmd COVER "\"$DV\" domain encrypt \"$DOMAIN_NAME\" -f \"$TEST_FILE\" -o \"$SEALED_OUT\""

section "Instance Commands"
run_cmd COVER "\"$DV\" instance create -d \"$DOMAIN_NAME\" -n \"$INSTANCE_NAME_APPROVE\" --duration 1 --disk \"$DISK_PATH_1\""
run_cmd COVER "\"$DV\" instance create -d \"$DOMAIN_NAME\" -n \"$INSTANCE_NAME_REJECT\" --duration 1 --disk \"$DISK_PATH_2\""
run_cmd COVER "\"$DV\" domain show \"$DOMAIN_NAME\" --section instances"
run_cmd COVER "\"$DV\" instance list"
run_cmd COVER "\"$DV\" instance list -d \"$DOMAIN_NAME\""
run_cmd COVER "\"$DV\" instance list -d \"$DOMAIN_NAME\" --status pending"
run_cmd COVER "\"$DV\" instance show \"$INSTANCE_NAME_APPROVE\""
run_cmd COVER "\"$DV\" instance show \"$INSTANCE_NAME_REJECT\""

section "Audit Commands (Instance)"
run_cmd COVER "\"$DV\" audit list --type instance --domain \"$DOMAIN_NAME\""
run_cmd COVER "\"$DV\" audit instance-detail \"$INSTANCE_NAME_APPROVE\""
run_cmd COVER "\"$DV\" audit instance \"$INSTANCE_NAME_APPROVE\" --action approve"
run_cmd COVER "\"$DV\" audit instance-detail \"$INSTANCE_NAME_REJECT\""
run_cmd COVER "\"$DV\" audit instance \"$INSTANCE_NAME_REJECT\" --action reject"

section "Instance Runtime Commands (Approved Instance Only)"
run_cmd COVER "\"$DV\" instance start \"$INSTANCE_NAME_APPROVE\" --force"
run_cmd COVER "\"$DV\" instance add-whitelist \"$INSTANCE_NAME_APPROVE\" -p /bin/echo --reason \"linux覆盖测试1\""
run_cmd COVER "\"$DV\" instance add-whitelist \"$INSTANCE_NAME_APPROVE\" -p /bin/ls --reason \"linux覆盖测试2\""
run_cmd COVER "\"$DV\" instance add-whitelist \"$INSTANCE_NAME_APPROVE\" -p /bin/cat --reason \"linux覆盖测试3\""
run_cmd COVER "\"$DV\" instance remove-whitelist \"$INSTANCE_NAME_APPROVE\" -p /bin/echo"
run_cmd COVER "\"$DV\" instance import \"$INSTANCE_NAME_APPROVE\" -f \"$IMPORTED_FILE\""
run_cmd COVER "\"$DV\" instance import \"$INSTANCE_NAME_APPROVE\" -f \"$SEALED_OUT\""
run_cmd COVER "\"$DV\" instance export \"$INSTANCE_NAME_APPROVE\" -f \"$EXPORT_FILE\" --reason \"$EXPORT_REASON\""

section "Audit Commands (Export)"
run_cmd COVER "\"$DV\" audit list --type export --domain \"$DOMAIN_NAME\""
EXPORT_ID="$(extract_export_id)"
EXPORT_FILE_CODE="$(extract_export_file_code)"
if [[ -n "$EXPORT_ID" && -n "$EXPORT_FILE_CODE" ]]; then
  run_cmd COVER "\"$DV\" audit export-detail \"$EXPORT_ID\" --file-code \"$EXPORT_FILE_CODE\""
  run_cmd COVER "\"$DV\" audit export \"$EXPORT_ID\" --file-code \"$EXPORT_FILE_CODE\" --action approve"
else
  run_cmd COVER "\"$DV\" audit export-detail A00000000000000000 --file-code F00000000000000000"
  run_cmd COVER "\"$DV\" audit export A00000000000000000 --file-code F00000000000000000 --action reject"
fi

section "Message Commands"
run_cmd COVER "\"$DV\" message list"
run_cmd COVER "\"$DV\" message list --filter unread"
run_cmd COVER "\"$DV\" message list --page 1 --size 10"
MSG_ID="$(extract_message_id)"
if [[ -n "$MSG_ID" ]]; then
  run_cmd COVER "\"$DV\" message show \"$MSG_ID\""
  run_cmd COVER "\"$DV\" message read \"$MSG_ID\""
  run_cmd COVER "\"$DV\" message delete \"$MSG_ID\" --force"
else
  run_cmd COVER "\"$DV\" message show msg_dummy"
  run_cmd COVER "\"$DV\" message read msg_dummy"
  run_cmd COVER "\"$DV\" message delete msg_dummy --force"
fi
run_cmd COVER "\"$DV\" message read-all"

section "Cleanup Commands"
run_cmd COVER "\"$DV\" instance delete \"$INSTANCE_NAME_APPROVE\" --force"
run_cmd COVER "\"$DV\" instance delete \"$INSTANCE_NAME_REJECT\" --force"
run_cmd COVER "\"$DV\" domain close \"$DOMAIN_NAME\" --force"

section "Auth Logout Coverage"
# run_cmd COVER "\"$DV\" auth logout"
# run_cmd COVER "\"$DV\" auth whoami"

section "Summary"
log "[SUMMARY] total=$TOTAL failed=$FAILED strict=$STRICT"
log "[SUMMARY] log=$LOG_FILE"
if [[ "$STRICT" == "1" && "$FAILED" -gt 0 ]]; then
  exit 1
fi
exit 0
