#include "telemetry/dscc_error_policy.h"

#include <QMetaType>

#include "dscc/common/notification.h"

namespace telemetry {

bool ExtractNotificationCode(const dscc::detail::LogFieldList& fields, int* out) {
  for (const auto& field : fields) {
    if (field.first != QLatin1String("code")) {
      continue;
    }
    switch (static_cast<QMetaType::Type>(field.second.type())) {
      case QMetaType::Int:
      case QMetaType::UInt:
      case QMetaType::LongLong:
      case QMetaType::ULongLong:
        *out = field.second.toInt();
        return true;
      default:
        break;
    }
  }
  return false;
}

bool IsInternalDsccCode(int code) {
  using N = dscc::Notification;
  switch (static_cast<N::NotificationCode>(code)) {
    // ---- 本地 DB 完整性与生命周期 ----
    // 打不开、建不出、schema 不对：数据落不了盘，后面所有业务都是错的。
    case N::kCreateDbDirFailed:
    case N::kCreateDbSchemaError:
    case N::kOpenDbError:
    case N::kDbNotInitialized:
    case N::kDomainDbError:
    case N::kDomainDbKeyMetaDbPathRequired:
    case N::kDomainDbKeyBase64DecodeFailed:
    case N::kDomainDbKeyMetaDbAccessFailed:
    case N::kDomainDbKeyMissingForEncryptedDb:
    case N::kChangeUserDbPathMoveFilesFailed:

    // ---- 本地 DB 读写失败 ----
    // 只收 *Failed，不收 *NotFound：查不到是正常业务结果，读写失败才是故障。
    case N::kLoadDomainFailed:
    case N::kSaveDomainFailed:
    case N::kLoadVisibleUsersFailed:
    case N::kSaveVisibleUsersFailed:
    case N::kLoadInstanceFailed:
    case N::kSaveInstanceFailed:
    case N::kDeleteInstanceRecordFailed:
    case N::kLoadAuditFailed:
    case N::kSaveAuditFailed:
    case N::kLoadAuditsFailed:
    case N::kDeleteAuditFailed:
    case N::kSaveEncryptRecordFailed:
    case N::kLoadEncryptRecordFailed:
    case N::kSaveTransferRecordFailed:
    case N::kLoadTransferRecordFailed:
    case N::kDeleteTransferRecordFailed:
    case N::kSaveInstanceVolumeBindingFailed:
    case N::kLoadInstanceVolumeBindingFailed:
    case N::kDeleteInstanceVolumeBindingFailed:
    case N::kReserveInstanceVolumeUuidFailed:
    case N::kReadMessageUpdateLocalFailed:
    case N::kReadAllMessagesUpdateLocalFailed:
    case N::kDeleteMessageLocalFailed:
    case N::kUpdaterLoadAuditFailed:
    case N::kUpdaterSaveAuditFailed:
    case N::kUpdaterDeleteAuditFailed:
    case N::kUpdaterLoadDomainFailed:
    case N::kUpdaterSaveDomainFailed:
    case N::kUpdaterLoadInstanceFailed:
    case N::kUpdaterSaveInstanceFailed:
    case N::kUpdaterDeleteInstanceFailed:
    case N::kUpdaterLoadMessageFailed:
    case N::kUpdaterSaveMessageFailed:
    case N::kUpdaterDeleteMessageFailed:
    case N::kUpdaterMergeFailed:

    // ---- 加密引擎异常 ----
    // 入参校验类（*Empty / *NotFound）不在此列，那是调用方或用户的问题；
    // 这里收的是密钥材料明明齐备、底层库仍然失败。
    case N::kCryptoEncryptYcryptoFailed:
    case N::kCryptoDecryptYcryptoFailed:
    case N::kCryptoEncryptException:
    case N::kCryptoDecryptException:
    case N::kCreateDomainGenerateKeyPairFailed:
    case N::kAuditRequestSignApprovalFailed:
    case N::kAuditRequestInvalidDomainPrivateKey:
    case N::kAuditInstanceRequestInvalidDomainPrivateKey:
    case N::kAuditInstanceRequestEncryptDomainPriKeyFailed:
    case N::kStartInstanceDecryptKeyFailed:
    case N::kImportFileResolveKeyFailed:
    case N::kUpdaterInvalidDomainPriKey:

    // ---- trammel 内核集成 ----
    // 设备节点打不开 / ioctl 失败 = 模块没装、版本不匹配或受控操作被内核拒绝。
    // 注：CoreLib 自 94b51b26 起为保持 NotificationCode 枚举布局稳定，也将白名单/
    // raw-helper 租约达上限（ENOSPC）、目录注册 EXDEV 及 automount/跟踪不可用
    // （EOPNOTSUPP）复用到 kTrammelIoctlFailed（通过 reason 字段区分）；本表仅按
    // 整型枚举码分级，仍统一归入上报白名单。
    case N::kTrammelOpenDeviceFailed:
    case N::kTrammelIoctlFailed:
    // 就绪门禁：模块根本没加载，或已加载的模块不认这个 dvagentd（多为升级后未重启，
    // 也可能是二进制被替换）——这台机器上的安全域此刻没有保护，要看得见。
    // kTrammelModuleOutdated 不在此列：旧模块 + 同一个 dvagentd，重启即消失。
    case N::kTrammelModuleNotLoaded:
    case N::kTrammelCallerNotAuthorized:
    // 模块连是不是 DVAgent都没能判断出来（例如读不到可执行文件）——内核侧故障。
    case N::kTrammelCallerCheckFailed:
    // 设备已被某个安全域覆盖，却对不上本次开机记下的域 id：内核与本地记录不一致。
    case N::kTrammelDomainAlreadyRegistered:
    // dvagentd 不在第一条 argv 白名单固定的可信挂载视图里（例如 unit 加了
    // PrivateTmp/ProtectSystem 之类的沙箱）——部署缺陷，重启前 argv 白名单全部失效。
    // kTrammelModuleInitializing 不在此列：模块尚未发布钩子，稍后重试即可。
    case N::kTrammelMountViewMismatch:
    case N::kTrammelPlatformUnsupported:
    case N::kTrammelInvalidDomainId:
    case N::kRemoveWhitelistMissingTrammelDomain:
    // argv 白名单的 ioctl 载荷在 CoreLib 侧已经过 ValidateArgvWhitelistSpec，
    // 走到这一层还超限/越界，说明两边的上限对不上或组装逻辑有 bug——不是用户
    // 能改对的输入问题（那些在 kWhitelistArgv* 里，属正常拒绝，不上报）。
    case N::kTrammelArgvEmpty:
    case N::kTrammelArgvTooMany:
    case N::kTrammelArgvTooLong:
    case N::kTrammelArgvTooManyFileRefs:
    case N::kTrammelArgvFileRefOutOfRange:
    case N::kTrammelArgvInvalidMatchMode:

    // ---- 后端返回违反契约 ----
    // 网络抖动、业务失败码（kFailedResultCode）不算；解析不出来、该有的字段没有，
    // 说明两端协议对不上，需要有人看一眼。
    case N::kInvalidJson:
    case N::kMissingResultCode:
    case N::kInvalidServerTime:
    case N::kOpenBaoInvalidJson:
    case N::kOpenBaoMissingClientToken:
    case N::kOpenBaoMissingEntityId:
    case N::kOpenBaoMissingCiphertext:
    case N::kOpenBaoMissingPlaintext:
    case N::kOpenBaoMissingDataKeyPlaintext:
    case N::kOpenBaoMissingDataKeyCiphertext:
    case N::kUpdaterInvalidDataArray:
    case N::kUpdaterMissingRequiredField:
    case N::kUpdaterInvalidFieldValue:
    case N::kUpdaterInvalidFileList:
    case N::kUpdaterInvalidFileObject:

    // ---- 宿主机工具链与进程原语 ----
    // 注意与 kStorage* 的其余成员区分：那些是"你的盘没插/已挂载/有 LUKS 签名"
    // 这类用户前置条件，已降级为 Logs。这里收的是 blkid/wipefs/ldd 找不到、
    // pipe/fork 失败——线上真出现过 exitCode 127（探测签名时 blkid 缺失），
    // 那是装包漏了依赖，不是用户的问题。
    case N::kStorageCommandNotFound:
    case N::kStoragePipeFailed:
    case N::kStorageForkFailed:
    case N::kStorageReadOutputFailed:
    case N::kStorageWaitFailed:
    case N::kStorageSignatureProbeFailed:
    case N::kStoragePlatformUnsupported:
    case N::kInstanceApplyLddNotFound:
    case N::kInstanceApplyPipeFailed:
    case N::kInstanceApplyForkFailed:
    case N::kInstanceApplyPlatformUnsupported:
      return true;

    default:
      // 其余一律降级：网络/HTTP/Soketi 传输错误、全部 *NotFound / *Empty /
      // 入参校验、以及所有"磁盘前置条件"类 kStorage*（含 kStorageInstanceVolumeMissing，
      // 后台同步每 10 秒重报一次的那个）。它们仍然进 breadcrumb 与 Sentry Logs。
      return false;
  }
}

}  // namespace telemetry
