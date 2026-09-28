// 分级表与通知码提取的回归测试。独立编译，不进 CMake：
//   g++ -std=c++17 $(cat /tmp/inc.txt) policy_test.cpp \
//       src/telemetry/dscc_error_policy.cpp -o policy_test -lQt5Core
#include <cstdio>

#include "dscc/common/notification.h"
#include "dscc/core/common/logger.h"
#include "telemetry/dscc_error_policy.h"

using N = dscc::Notification;

static int fails = 0;

static void Check(const char* name, N::NotificationCode c, bool want) {
  const bool got = telemetry::IsInternalDsccCode(static_cast<int>(c));
  if (got != want) {
    ++fails;
    printf("  FAIL %-42s code=%-4d want=%d got=%d\n", name, static_cast<int>(c), want, got);
  } else {
    printf("  ok   %-42s code=%-4d -> %s\n", name, static_cast<int>(c), got ? "Issue" : "Logs");
  }
}

static void CheckCode(const char* name, const dscc::detail::LogFieldList& fields, bool want_found,
                      int want_code) {
  int got = -12345;
  const bool found = telemetry::ExtractNotificationCode(fields, &got);
  const bool ok = (found == want_found) && (!want_found || got == want_code);
  if (!ok) {
    ++fails;
    printf("  FAIL %-46s found=%d code=%d\n", name, found, got);
  } else {
    printf("  ok   %-46s -> %s\n", name, found ? "code" : "no-code(按内部故障处理)");
  }
}

static void ClassificationTests() {
  printf("--- 应降级为 Logs（噪音源）---\n");
  Check("kStorageInstanceVolumeMissing", N::kStorageInstanceVolumeMissing, false);
  Check("kStorageDeviceAlreadyMounted", N::kStorageDeviceAlreadyMounted, false);
  Check("kStorageDeviceHasHolders", N::kStorageDeviceHasHolders, false);
  Check("kStorageUnsupportedSignature", N::kStorageUnsupportedSignature, false);
  Check("kStorageResolveDevicePathFailed", N::kStorageResolveDevicePathFailed, false);
  Check("kStorageLuksActivateFailed", N::kStorageLuksActivateFailed, false);
  Check("kDomainNotFound", N::kDomainNotFound, false);
  Check("kInstanceNotFound", N::kInstanceNotFound, false);
  Check("kFailedResultCode", N::kFailedResultCode, false);
  Check("kNetworkError", N::kNetworkError, false);
  Check("kHttpResponseError", N::kHttpResponseError, false);
  Check("kOpenBaoHttpErrorWithReason", N::kOpenBaoHttpErrorWithReason, false);
  Check("kDomainDbKeyOpenBaoTimeout", N::kDomainDbKeyOpenBaoTimeout, false);
  Check("kCreateInstanceInvalidApplyFile", N::kCreateInstanceInvalidApplyFile, false);
  Check("kTrammelModuleOutdated", N::kTrammelModuleOutdated, false);
  Check("kTrammelDomainLimitReached", N::kTrammelDomainLimitReached, false);

  printf("--- 应保留为 Issue（真故障）---\n");
  Check("kOpenDbError", N::kOpenDbError, true);
  Check("kCreateDbSchemaError", N::kCreateDbSchemaError, true);
  Check("kDomainDbError", N::kDomainDbError, true);
  Check("kDomainDbKeyMissingForEncryptedDb", N::kDomainDbKeyMissingForEncryptedDb, true);
  Check("kTrammelOpenDeviceFailed", N::kTrammelOpenDeviceFailed, true);
  Check("kTrammelIoctlFailed", N::kTrammelIoctlFailed, true);
  Check("kTrammelModuleNotLoaded", N::kTrammelModuleNotLoaded, true);
  Check("kTrammelCallerNotAuthorized", N::kTrammelCallerNotAuthorized, true);
  Check("kTrammelCallerCheckFailed", N::kTrammelCallerCheckFailed, true);
  Check("kTrammelDomainAlreadyRegistered", N::kTrammelDomainAlreadyRegistered, true);
  Check("kTrammelMountViewMismatch", N::kTrammelMountViewMismatch, true);
  Check("kTrammelModuleInitializing", N::kTrammelModuleInitializing, false);
  Check("kCryptoDecryptException", N::kCryptoDecryptException, true);
  Check("kCryptoEncryptYcryptoFailed", N::kCryptoEncryptYcryptoFailed, true);
  Check("kMissingResultCode", N::kMissingResultCode, true);
  Check("kInvalidJson", N::kInvalidJson, true);
  Check("kOpenBaoMissingClientToken", N::kOpenBaoMissingClientToken, true);
  Check("kStorageCommandNotFound", N::kStorageCommandNotFound, true);
  Check("kStorageSignatureProbeFailed", N::kStorageSignatureProbeFailed, true);
  Check("kSaveDomainFailed", N::kSaveDomainFailed, true);
}

static void CodeExtractionTests() {
  printf("--- 通知码提取：params 里的同名 code 不得顶掉通知码 ---\n");

  // NotificationFields 的真实形状：整型 code 在前，text 次之，params 在后。
  CheckCode("普通通知 code=196 在前",
            {{QStringLiteral("code"), 196},
             {QStringLiteral("text"), QStringLiteral("x")},
             {QStringLiteral("path"), QStringLiteral("/dev/sdb1")}},
            true, 196);

  // domain_db 的 traceError：params 带字符串 code（线上显示成 "Error" 的那条）。
  CheckCode("DomainDb: 字符串 code=Error 顶不掉 271",
            {{QStringLiteral("code"), 271},
             {QStringLiteral("text"), QStringLiteral("x")},
             {QStringLiteral("code"), QStringLiteral("Error")},
             {QStringLiteral("msg"), QStringLiteral("m")}},
            true, 271);

  // luks_volume：params 带整型 errno code，同样不能顶掉通知码。
  CheckCode("LUKS: 整型 errno code=-22 顶不掉 205",
            {{QStringLiteral("code"), 205},
             {QStringLiteral("text"), QStringLiteral("x")},
             {QStringLiteral("code"), -22}},
            true, 205);

  // LogOperationFailure 的形状：operation/operation_id/ctx 在前，code 在后。
  CheckCode("LogOperationFailure: ctx 在前 code 在后",
            {{QStringLiteral("operation"), QStringLiteral("CreateInstance")},
             {QStringLiteral("operation_id"), 0},
             {QStringLiteral("phase"), QStringLiteral("scan")},
             {QStringLiteral("code"), 196},
             {QStringLiteral("text"), QStringLiteral("x")}},
            true, 196);

  // CoreLib 自己的 LogError 不带码 —— 调用方须按内部故障处理。
  CheckCode("LogError 无 code", {{QStringLiteral("path"), QStringLiteral("/root/x")}}, false, 0);
}

int main() {
  ClassificationTests();
  CodeExtractionTests();
  if (fails) {
    printf("\n*** %d 项不符合预期 ***\n", fails);
    return 1;
  }
  printf("\n全部符合预期\n");
  return 0;
}
