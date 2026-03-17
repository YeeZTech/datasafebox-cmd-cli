#include "AuditCommands.h"
#include "AuthCommands.h"
#include "db/Database.h"
#include "utils/TablePrinter.h"
#include "utils/Utils.h"
#include "utils/JsonHelper.h"
#include "crypto/EncryptUtils.h"
#include "net/ApiClient.h"
#include "net/SyncManager.h"
#include <core/byte.h>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>

#if defined(PLATFORM_LINUX)
#include "trammel_dev.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace {
const char* kTrammelDomainIdKey = "trammel_domain_id";

std::string instanceStatusFromBackend(int status) {
    switch (status) {
        case 0: return "待审核";
        case 1: return "已授权";
        case 2: return "已拒绝";
        case 3: return "运行中";
        case 4: return "已结束";
        case 5: return "已关闭";
        default: return "未知";
    }
}

std::string formatDurationMonths(const std::string& duration) {
    if (duration.empty()) {
        return "-";
    }
    return duration + "个月";
}

std::string exportApplyStatusFromBackend(int isApproved) {
    switch (isApproved) {
        case 0: return "待审核";
        case 1: return "已授权";
        case 2: return "已拒绝";
        default: return "未知";
    }
}

bool isNullLiteral(const std::string& value) {
    return value == "null";
}

std::string displayNullableText(const std::string& value) {
    return (value.empty() || isNullLiteral(value)) ? "-" : value;
}

std::string buildAuditFilePath(const DomainInstance& instance, const std::string& fileName) {
    if (instance.diskPartition.empty() || fileName.empty()) {
        return fileName;
    }
    std::string path = instance.diskPartition;
    if (path.back() != '/' && path.back() != '\\') {
        path += "/";
    }
    path += fileName;
    return path;
}

std::string applyAuditLabel(int applyType) {
    switch (applyType) {
        case 1: return "进程白名单申请";
        case 2: return "文件导出申请";
        default: return "申请";
    }
}

std::string applyAuditReasonLabel(int applyType) {
    return applyType == 1 ? "申请原因" : "导出原因";
}

std::string applyAuditFilesTitle(int applyType) {
    return applyType == 1 ? "申请白名单的文件:" : "申请导出的文件:";
}

std::string formatApplyFileItem(const ExportFileItem& item) {
    if (!item.fileName.empty() && !item.filePath.empty()) {
        return item.fileName + " (" + item.filePath + ")";
    }
    if (!item.fileName.empty()) {
        return item.fileName;
    }
    if (!item.filePath.empty()) {
        return item.filePath;
    }
    return "-";
}

struct ApplyAuditContext {
    std::unique_ptr<ExporAudit> request;
    std::unique_ptr<DomainInstance> instance;
    std::unique_ptr<Domain> domainDetail;
    std::string currentUser;
};

int loadApplyAuditContext(Database& db,
                          const std::string& applyCode,
                          int expectedApplyType,
                          const std::string& permissionAction,
                          ApplyAuditContext& ctx) {
    ctx.currentUser = AuthCommands::getCurrentUser();
    ctx.request = db.getExporAuditByApplyCode(applyCode);
    if (!ctx.request) {
        Output::printError("未找到" + applyAuditLabel(expectedApplyType) + ": " + applyCode);
        return 5;
    }
    if (ctx.request->applyType != expectedApplyType) {
        Output::printError("申请 \"" + applyCode + "\" 属于" +
                           applyAuditLabel(ctx.request->applyType) +
                           "，不能按" + applyAuditLabel(expectedApplyType) + "处理");
        return 7;
    }

    ctx.instance = db.getDomainInstance(ctx.request->instanceCode);
    if (!ctx.instance) {
        Output::printError("无法获取实例信息");
        return 5;
    }

    ctx.domainDetail = db.getDomain(ctx.instance->domainPubKey);
    if (!ctx.domainDetail || ctx.domainDetail->creator != ctx.currentUser) {
        Output::printError("只有安全域创建者才能" + permissionAction + applyAuditLabel(expectedApplyType));
        return 4;
    }

    return 0;
}

int showApplyDetailCommon(const CommandOptions& options, int expectedApplyType) {
    std::string applyCode = options.getPositionalArg(0);
    if (applyCode.empty()) {
        Output::printError("请提供申请编码");
        return 2;
    }

    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }

    ApplyAuditContext ctx;
    int rc = loadApplyAuditContext(db, applyCode, expectedApplyType, "查看", ctx);
    if (rc != 0) {
        return rc;
    }

    std::cout << std::endl;
    std::cout << applyAuditLabel(expectedApplyType) << "详情" << std::endl;

    std::vector<std::pair<std::string, std::string>> items = {
        {"申请编号", ctx.request->applyCode.empty() ? std::to_string(ctx.request->id) : ctx.request->applyCode},
        {"状态", ctx.request->status},
        {"申请方", ctx.request->applicant.empty() ? ctx.instance->creator : ctx.request->applicant},
        {"申请时间", ctx.request->applyTime},
        {"文件数量", std::to_string(ctx.request->fileCount)},
        {"文件大小", Output::formatFileSize(ctx.request->totalFileSize)},
        {applyAuditReasonLabel(expectedApplyType), displayNullableText(ctx.request->reason)}
    };
    Output::printDetailBox("申请详情", items);

    std::cout << std::endl << applyAuditFilesTitle(expectedApplyType) << std::endl;
    if (ctx.request->fileItems.empty()) {
        Output::printInfo("暂无文件项。");
        return 0;
    }

    for (size_t i = 0; i < ctx.request->fileItems.size(); ++i) {
        std::cout << "  " << (i + 1) << ". "
                  << formatApplyFileItem(ctx.request->fileItems[i]) << std::endl;
    }

    return 0;
}

int auditApplyCommon(const CommandOptions& options, int expectedApplyType) {
    std::string applyCode = options.getPositionalArg(0);
    std::string action = options.getOption("action");

    if (applyCode.empty()) {
        Output::printError("请提供申请编码");
        return 2;
    }
    if (action.empty()) {
        Output::printError("请提供审核操作 (--action): approve 或 reject");
        return 2;
    }
    if (action != "approve" && action != "reject") {
        Output::printError("审核操作必须是 'approve' 或 'reject'");
        return 2;
    }

    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }

    ApplyAuditContext ctx;
    int rc = loadApplyAuditContext(db, applyCode, expectedApplyType, "审核", ctx);
    if (rc != 0) {
        return rc;
    }

    std::string requestApplyCode = ctx.request->applyCode.empty() ? applyCode : ctx.request->applyCode;
    if (ctx.request->status != "待审核") {
        Output::printError(applyAuditLabel(expectedApplyType) + " \"" + requestApplyCode +
                           "\" 状态为 \"" + ctx.request->status + "\"，无法审核");
        return 7;
    }

    std::string newStatus = (action == "approve") ? "已授权" : "已拒绝";

    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        std::string token;
        auto currentUserInfo = db.getUserByUsername(ctx.currentUser);
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }
        int isApproved = (action == "approve") ? 1 : 2;
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/instanceApply/approve");
            return 1;
        }
        if (ctx.request->fileItems.empty()) {
            Output::printError("未获取到" + applyAuditLabel(expectedApplyType) +
                               "文件列表，无法调用 /api/instanceApply/approve");
            return 1;
        }
        for (const auto& item : ctx.request->fileItems) {
            if (item.fileCode.empty()) {
                Output::printError(applyAuditLabel(expectedApplyType) +
                                   "中存在空的fileCode，无法调用 /api/instanceApply/approve");
                return 1;
            }

            std::string approveSign;
            if (isApproved == 1) {
                std::string signError;
                if (!EncryptUtils::buildApproveSign(ctx.domainDetail->privateKey,
                                                   item.fileHash,
                                                   approveSign,
                                                   signError)) {
                    Output::printError("生成 approveSign 失败(fileCode=" + item.fileCode + "): " + signError);
                    return 1;
                }
            }

            if (!api.approveInstanceApply(token, requestApplyCode, item.fileCode, isApproved, approveSign, "")) {
                Output::printError("调用后端接口失败: 审核" +
                                   applyAuditLabel(expectedApplyType) +
                                   "(fileCode=" + item.fileCode + ")");
                return 1;
            }
        }
    }

    if (!db.updateExporAuditStatus(std::to_string(ctx.request->id), newStatus)) {
        Output::printError("审核操作失败");
        return 1;
    }

    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(ctx.currentUser);

    std::stringstream auditPayload;
    auditPayload << "{\"id\":\"" << ctx.request->id
                 << "\",\"status\":\"" << JsonHelper::escapeJsonString(newStatus) << "\"}";
    syncMgr.enqueueMutation("export_audit", std::to_string(ctx.request->id), "upsert", auditPayload.str());

    std::cout << std::endl;
    if (action == "approve") {
        Output::printSuccess(applyAuditLabel(expectedApplyType) + "已通过！");
        std::cout << std::endl;
        std::cout << "申请编号 \"" << requestApplyCode
                  << "\" 状态已更新为: 已授权" << std::endl;
        if (expectedApplyType == 2) {
            std::cout << "申请者 \"" << ctx.instance->creator << "\" 现在可以导出相关文件。" << std::endl;
        }
    } else {
        Output::printSuccess(applyAuditLabel(expectedApplyType) + "已拒绝。");
        std::cout << std::endl;
        std::cout << "申请编号 \"" << requestApplyCode
                  << "\" 状态已更新为: 已拒绝" << std::endl;
    }

    return 0;
}

bool syncPendingInstancesFromAuditApi(Database& db,
                                      ApiClient::Client& api,
                                      const std::string& token,
                                      std::string& error) {
    error.clear();

    auto listResult = api.listAuditDomainInstances(token, 1, -1, "");
    if (!listResult.ok) {
        error = "调用 /api/instance/listAudit 失败";
        if (!listResult.error.empty()) {
            error += ": " + listResult.error;
        }
        return false;
    }

    for (const auto& remote : listResult.instances) {
        if (remote.instanceCode.empty()) {
            continue;
        }

        std::string remoteStatus = instanceStatusFromBackend(remote.instanceStatus);
        auto detailResult = api.detailDomainInstance(token, remote.instanceCode);
        if (!detailResult.ok) {
            error = "调用 /api/instance/detail 失败(instanceCode=" + remote.instanceCode + ")";
            if (!detailResult.error.empty()) {
                error += ": " + detailResult.error;
            }
            return false;
        }

        auto local = db.getDomainInstance(remote.instanceCode);
        if (local) {
            continue;
        }

        DomainInstance instance;
        instance.instanceCode = remote.instanceCode;
        instance.status = remoteStatus;
        instance.name = !detailResult.instance.instanceName.empty()
                        ? detailResult.instance.instanceName
                        : remote.instanceName;
        if (!detailResult.instance.authUserName.empty()) {
            instance.creator = detailResult.instance.authUserName;
        } else if (!detailResult.instance.userDisplayName.empty()) {
            instance.creator = detailResult.instance.userDisplayName;
        } else if (!remote.authUserName.empty()) {
            instance.creator = remote.authUserName;
        } else {
            instance.creator = remote.userDisplayName;
        }
        instance.createdAt = !detailResult.instance.createTime.empty()
                             ? detailResult.instance.createTime
                             : remote.createTime;
        if (detailResult.totalRunTime > 0) {
            instance.duration = std::to_string(detailResult.totalRunTime);
        }
        if (detailResult.instance.volumnSize > 0) {
            instance.volumnSize = detailResult.instance.volumnSize;
        }

        std::unique_ptr<Domain> domain;
        if (!remote.domainCode.empty()) {
            domain = db.findDomainByIdentifier(remote.domainCode);
        }
        if (!domain && !remote.domainName.empty()) {
            domain = db.findDomainByIdentifier(remote.domainName);
        }
        if (domain) {
            instance.domainPubKey = domain->publicKey;
        }

        if (!db.saveDomainInstance(instance)) {
            error = "保存本地实例缓存失败: " + remote.instanceCode;
            return false;
        }
    }

    return true;
}

bool syncPendingApplyAuditsFromAuditApi(Database& db,
                                        ApiClient::Client& api,
                                        const std::string& token,
                                        int applyType,
                                        const std::string& applyLabel,
                                        std::string& error) {
    error.clear();

    auto listResult = api.listAuditInstanceApplies(token, applyType, 1, -1, "");
    if (!listResult.ok) {
        error = "调用 /api/instanceApply/listAudit 失败";
        if (!listResult.error.empty()) {
            error += ": " + listResult.error;
        }
        return false;
    }

    struct ApplyAuditGroup {
        std::string applyCode;
        std::string instanceCode;
        std::string instanceName;
        std::string authUserName;
        std::string userDisplayName;
        int isApproved = 0;
        std::string applyTime;
    };

    std::vector<ApplyAuditGroup> groupedItems;
    std::map<std::string, size_t> groupIndexByApplyCode;
    for (const auto& item : listResult.items) {
        if (item.applyCode.empty()) {
            continue;
        }
        auto it = groupIndexByApplyCode.find(item.applyCode);
        if (it == groupIndexByApplyCode.end()) {
            groupIndexByApplyCode[item.applyCode] = groupedItems.size();
            groupedItems.push_back({item.applyCode,
                                    item.instanceCode,
                                    item.instanceName,
                                    item.authUserName,
                                    item.userDisplayName,
                                    item.isApproved,
                                    item.applyTime});
        }
    }

    for (const auto& grouped : groupedItems) {
        if (db.getExporAuditByApplyCode(grouped.applyCode)) {
            continue;
        }

        auto instance = db.getDomainInstance(grouped.instanceCode);
        if (!instance) {
            Output::printWarning("未找到本地实例，跳过同步" + applyLabel + ": " + grouped.instanceCode);
            continue;
        }
        if (instance->domainPubKey.empty()) {
            Output::printWarning("本地实例缺少所属安全域公钥，跳过同步" + applyLabel + ": " + grouped.instanceCode);
            continue;
        }

        auto filesResult = api.listInstanceApplyFiles(token, grouped.applyCode, 1, -1);
        if (!filesResult.ok) {
            error = "调用 /api/instanceApply/files 失败(applyCode=" + grouped.applyCode + ")";
            if (!filesResult.error.empty()) {
                error += ": " + filesResult.error;
            }
            return false;
        }

        std::vector<ExportFileItem> fileItems;
        fileItems.reserve(filesResult.items.size());
        long long totalFileSize = 0;
        std::string rejectReason;
        for (const auto& file : filesResult.items) {
            ExportFileItem item;
            item.fileCode = file.fileCode;
            item.fileName = file.fileName;
            if (applyType == 2) {
                item.filePath = buildAuditFilePath(*instance, file.fileName);
            }
            item.fileHash = file.fileHash;
            item.fileSize = file.fileSize;
            totalFileSize += file.fileSize;
            fileItems.push_back(item);
            if (rejectReason.empty() && !file.rejectReason.empty() && !isNullLiteral(file.rejectReason)) {
                rejectReason = file.rejectReason;
            }
        }

        ExporAudit audit;
        audit.applyCode = grouped.applyCode;
        audit.applyType = applyType;
        audit.instanceCode = grouped.instanceCode;
        audit.publicKey = instance->domainPubKey;
        audit.applicant = grouped.userDisplayName.empty() ? grouped.authUserName : grouped.userDisplayName;
        audit.fileCount = static_cast<int>(fileItems.size());
        audit.totalFileSize = totalFileSize;
        audit.status = exportApplyStatusFromBackend(grouped.isApproved);
        audit.applyTime = grouped.applyTime;
        audit.reason = rejectReason;
        audit.fileItems = fileItems;

        if (!db.createExporAudit(audit)) {
            error = "保存本地" + applyLabel + "失败: " + grouped.applyCode;
            return false;
        }
    }

    return true;
}

int parseTrammelDomainId(const std::string& extra) {
    if (extra.empty()) {
        return 0;
    }
    auto obj = JsonHelper::parseJsonObject(extra);
    auto it = obj.find(kTrammelDomainIdKey);
    if (it == obj.end() || it->second.empty()) {
        return 0;
    }
    try {
        return std::stoi(it->second);
    } catch (...) {
        return 0;
    }
}

#if defined(PLATFORM_LINUX)
int hexNibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool parseSha256Hex(const std::string& hex, unsigned char out[TRAMMEL_HASH_LEN]) {
    if (hex.size() != TRAMMEL_HASH_LEN * 2) {
        return false;
    }
    for (size_t i = 0; i < TRAMMEL_HASH_LEN; ++i) {
        int hi = hexNibble(hex[i * 2]);
        int lo = hexNibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = static_cast<unsigned char>((hi << 4) | lo);
    }
    return true;
}

bool addProcWhitelistByIoctl(int domainId, const std::string& path,
                             const std::string& hashHex,
                             std::string& error) {
    if (domainId <= 0) {
        error = "内核domain_id无效";
        return false;
    }
    if (path.empty() || path.size() >= TRAMMEL_PATH_MAX) {
        error = "白名单路径为空或过长";
        return false;
    }

    unsigned char hashBytes[TRAMMEL_HASH_LEN] = {0};
    if (!parseSha256Hex(hashHex, hashBytes)) {
        error = "文件hash格式无效";
        return false;
    }

    int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
        return false;
    }

    struct trammel_ioctl_add_proc_whitelist req {};
    req.domain_id = static_cast<__s32>(domainId);
    req.path_len = static_cast<__u32>(path.size());
    std::memcpy(req.path, path.data(), path.size());
    std::memcpy(req.hash, hashBytes, TRAMMEL_HASH_LEN);

    int rc = ioctl(fd, TRAMMEL_IOCTL_ADD_PROC_WHITELIST, &req);
    int savedErrno = errno;
    close(fd);
    if (rc != 0) {
        error = "调用 TRAMMEL_IOCTL_ADD_PROC_WHITELIST 失败: " +
                std::string(std::strerror(savedErrno));
        return false;
    }
    return true;
}

bool addFileWhitelistByIoctl(const std::string& path,
                             const std::string& hashHex,
                             std::string& error) {
    if (path.empty() || path.size() >= TRAMMEL_PATH_MAX) {
        error = "白名单路径为空或过长";
        return false;
    }

    unsigned char hashBytes[TRAMMEL_HASH_LEN] = {0};
    if (!parseSha256Hex(hashHex, hashBytes)) {
        error = "文件hash格式无效";
        return false;
    }

    int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
        return false;
    }

    struct trammel_ioctl_add_whitelist req {};
    req.path_len = static_cast<__u32>(path.size());
    std::memcpy(req.path, path.data(), path.size());
    std::memcpy(req.hash, hashBytes, TRAMMEL_HASH_LEN);

    int rc = ioctl(fd, TRAMMEL_IOCTL_ADD_WHITELIST, &req);
    int savedErrno = errno;
    close(fd);
    if (rc != 0) {
        error = "调用 TRAMMEL_IOCTL_ADD_WHITELIST 失败: " +
                std::string(std::strerror(savedErrno));
        return false;
    }
    return true;
}

bool approveWhitelistToKernel(const DomainInstance& instance,
                              const ExporAudit& request,
                              std::string& error) {
    int domainId = parseTrammelDomainId(instance.extra);
    if (domainId <= 0) {
        error = "未找到实例关联的内核domain_id，请先确保实例已启动";
        return false;
    }
    if (request.fileItems.empty()) {
        error = "白名单申请不包含文件项";
        return false;
    }

    for (const auto& item : request.fileItems) {
        if (item.filePath.empty()) {
            error = "白名单申请包含空路径";
            return false;
        }
        if (item.fileHash.empty()) {
            error = "白名单申请缺少文件hash: " + item.filePath;
            return false;
        }
        std::string ioctlErr;
        if (!addProcWhitelistByIoctl(domainId, item.filePath, item.fileHash, ioctlErr)) {
            error = ioctlErr + "，文件: " + item.filePath;
            return false;
        }
    }
    return true;
}

bool approveExportFilesToKernel(const ExporAudit& request, std::string& error) {
    if (request.fileItems.empty()) {
        error = "导出申请不包含文件项";
        return false;
    }

    for (const auto& item : request.fileItems) {
        if (item.filePath.empty()) {
            error = "导出申请包含空路径";
            return false;
        }
        if (item.fileHash.empty()) {
            error = "导出申请缺少文件hash: " + item.filePath;
            return false;
        }
        std::string ioctlErr;
        if (!addFileWhitelistByIoctl(item.filePath, item.fileHash, ioctlErr)) {
            error = ioctlErr + "，文件: " + item.filePath;
            return false;
        }
    }
    return true;
}
#else
bool approveWhitelistToKernel(const DomainInstance&, const ExporAudit&, std::string&) {
    return true;
}

bool approveExportFilesToKernel(const ExporAudit&, std::string&) {
    return true;
}
#endif

bool resolveDomainCreatorAuthUserId(ApiClient::Client& api,
                                    const std::string& token,
                                    const std::string& currentUser,
                                    const Domain& domain,
                                    const User* currentUserInfo,
                                    std::string& authUserId,
                                    std::string& error) {
    authUserId.clear();
    error.clear();

    std::vector<std::string> candidates;
    candidates.push_back(currentUser);
    candidates.push_back(domain.creator);
    if (currentUserInfo) {
        candidates.push_back(currentUserInfo->authUserName);
    }

    std::set<std::string> seen;
    std::string lastError;
    for (const auto& candidate : candidates) {
        if (candidate.empty() || !seen.insert(candidate).second) {
            continue;
        }

        auto searchResult = api.userSearch(token, candidate);
        if (!searchResult.ok) {
            lastError = "调用 /api/user/searchUserByName 失败(userName=" + candidate + "): " +
                        searchResult.error;
            continue;
        }
        if (!searchResult.info.exist) {
            lastError = "未找到安全域创建者信息(userName=" + candidate + ")";
            continue;
        }
        if (searchResult.info.authUserId.empty()) {
            lastError = "安全域创建者缺少authUserId(userName=" + candidate + ")";
            continue;
        }
        if (domain.domainCode.empty()) {
            lastError = "安全域缺少domainCode";
            continue;
        }

        authUserId = searchResult.info.authUserId + domain.domainCode;
        return true;
    }

    error = lastError.empty() ? "无法解析安全域创建者authUserId" : lastError;
    return false;
}
} // namespace

namespace AuditCommands {

int execute(const std::string& action, const CommandOptions& options) {
    if (action.empty()) {
        printHelp();
        return 0;
    }
    
    if (options.help) {
        printActionHelp(action);
        return 0;
    }
    
    if (!AuthCommands::isLoggedIn()) {
        Output::printError("请先登录。使用 'dv auth login' 登录。");
        return 3;
    }
    
    if (action == "list") {
        return list(options);
    } else if (action == "instance-detail") {
        return instanceDetail(options);
    } else if (action == "instance") {
        return auditInstance(options);
    } else if (action == "whitelist-detail") {
        return whitelistDetail(options);
    } else if (action == "whitelist") {
        return auditWhitelist(options);
    } else if (action == "export-detail") {
        return exportDetail(options);
    } else if (action == "export") {
        return auditExport(options);
    } else {
        Output::printError("未知操作: " + action);
        printHelp();
        return 2;
    }
}

int list(const CommandOptions& options) {
    std::string typeFilter = options.getOption("type", "all");
    std::string domainId = options.getOption("domain", "");
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    std::string currentUser = AuthCommands::getCurrentUser();

    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        auto currentUserInfo = db.getUserByUsername(currentUser);
        std::string token = currentUserInfo ? currentUserInfo->token : "";
        if (token.empty()) {
            Output::printError("未获取到token，无法调用审核列表相关后端接口");
            return 1;
        }

        if (typeFilter == "all" || typeFilter == "instance" || typeFilter == "export" || typeFilter == "whitelist") {
            std::string syncError;
            if (!syncPendingInstancesFromAuditApi(db, api, token, syncError)) {
                Output::printError(syncError);
                return 1;
            }
        }

        if (typeFilter == "all" || typeFilter == "whitelist") {
            std::string syncError;
            if (!syncPendingApplyAuditsFromAuditApi(db, api, token, 1, "进程白名单申请", syncError)) {
                Output::printError(syncError);
                return 1;
            }
        }

        if (typeFilter == "all" || typeFilter == "export") {
            std::string syncError;
            if (!syncPendingApplyAuditsFromAuditApi(db, api, token, 2, "文件导出申请", syncError)) {
                Output::printError(syncError);
                return 1;
            }
        }
    }
    
    std::cout << std::endl;
    std::cout << "待审核列表" << std::endl;
    std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;
    
    // Instance audit list
    if (typeFilter == "all" || typeFilter == "instance") {
        auto pendingInstances = db.getPendingInstances(currentUser);
        
        // Filter by domain if specified
        if (!domainId.empty()) {
            auto domain = db.findDomainByIdentifier(domainId);
            if (domain) {
                std::vector<DomainInstance> filtered;
                for (const auto& inst : pendingInstances) {
                    if (inst.domainPubKey == domain->publicKey) {
                        filtered.push_back(inst);
                    }
                }
                pendingInstances = filtered;
            }
        }
        
        Output::printSectionHeader("实例化申请");
        std::cout << "(共 " << pendingInstances.size() << " 个)" << std::endl;
        
        if (pendingInstances.empty()) {
            Output::printInfo("暂无待审核的实例化申请。");
        } else {
            TablePrinter table;
            table.setHeaders({"#", "实例编码", "实例名称", "申请者", "申请时长", "申请时间"});
            
            int idx = 1;
            for (const auto& inst : pendingInstances) {
                table.addRow({
                    std::to_string(idx++),
                    inst.instanceCode,
                    inst.name,
                    inst.creator,
                    formatDurationMonths(inst.duration),
                    inst.createdAt
                });
            }
            table.print();
        }
    }

    // Process whitelist audit list
    if (typeFilter == "all" || typeFilter == "whitelist") {
        auto pendingWhitelists = db.getPendingApplyAuditsForCreator(currentUser, 1);

        // Filter by domain if specified
        if (!domainId.empty()) {
            auto domain = db.findDomainByIdentifier(domainId);
            if (domain) {
                std::vector<ExporAudit> filtered;
                for (const auto& audit : pendingWhitelists) {
                    if (audit.publicKey == domain->publicKey) {
                        filtered.push_back(audit);
                    }
                }
                pendingWhitelists = filtered;
            }
        }

        Output::printSectionHeader("进程白名单申请");
        std::cout << "(共 " << pendingWhitelists.size() << " 个)" << std::endl;

        if (pendingWhitelists.empty()) {
            Output::printInfo("暂无待审核的进程白名单申请。");
        } else {
            TablePrinter table;
            table.setHeaders({"#", "申请编号", "申请方", "应用名称", "申请时间"});

            int idx = 1;
            for (const auto& audit : pendingWhitelists) {
                std::string appName = "-";
                if (!audit.fileItems.empty()) {
                    const auto& mainItem = audit.fileItems.front();
                    appName = mainItem.fileName.empty()
                              ? (mainItem.filePath.empty() ? "-" : Utils::getFileName(mainItem.filePath))
                              : mainItem.fileName;
                }

                table.addRow({
                    std::to_string(idx++),
                    audit.applyCode.empty() ? std::to_string(audit.id) : audit.applyCode,
                    audit.applicant.empty() ? "-" : audit.applicant,
                    appName,
                    audit.applyTime
                });
            }
            table.print();
        }
    }
    
    // Export audit list
    if (typeFilter == "all" || typeFilter == "export") {
        auto pendingExports = db.getPendingApplyAuditsForCreator(currentUser, 2);
        
        // Filter by domain if specified
        if (!domainId.empty()) {
            auto domain = db.findDomainByIdentifier(domainId);
            if (domain) {
                std::vector<ExporAudit> filtered;
                for (const auto& exp : pendingExports) {
                    if (exp.publicKey == domain->publicKey) {
                        filtered.push_back(exp);
                    }
                }
                pendingExports = filtered;
            }
        }
        
        Output::printSectionHeader("文件导出申请");
        std::cout << "(共 " << pendingExports.size() << " 个)" << std::endl;
        
        if (pendingExports.empty()) {
            Output::printInfo("暂无待审核的文件导出申请。");
        } else {
            TablePrinter table;
            table.setHeaders({"#", "申请编号", "申请方", "文件数量", "文件大小", "申请时间"});
            
            int idx = 1;
            for (const auto& exp : pendingExports) {
                table.addRow({
                    std::to_string(idx++),
                    exp.applyCode.empty() ? std::to_string(exp.id) : exp.applyCode,
                    exp.applicant.empty() ? "-" : exp.applicant,
                    std::to_string(exp.fileCount),
                    Output::formatFileSize(exp.totalFileSize),
                    exp.applyTime
                });
            }
            table.print();
        }
    }
    
    return 0;
}

int instanceDetail(const CommandOptions& options) {
    std::string instanceCode = options.getPositionalArg(0);
    
    if (instanceCode.empty()) {
        Output::printError("请提供实例编码");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto instance = db.getDomainInstance(instanceCode);
    if (!instance) {
        Output::printError("未找到实例: " + instanceCode);
        return 5;
    }
    
    // Verify permission
    std::string currentUser = AuthCommands::getCurrentUser();
    auto domainDetail = db.getDomain(instance->domainPubKey);
    if (!domainDetail || domainDetail->creator != currentUser) {
        Output::printError("您没有权限查看此实例的审核详情");
        return 4;
    }
    
    std::cout << std::endl;
    std::cout << "安全域实例化申请详情" << std::endl;

    double storageGb = static_cast<double>(instance->volumnSize) / (1024.0 * 1024.0 * 1024.0);
    std::ostringstream storageSs;
    storageSs.setf(std::ios::fixed);
    storageSs << std::setprecision(2) << storageGb << " GB";
    
    std::vector<std::pair<std::string, std::string>> items = {
        {"实例编码", instance->instanceCode},
        {"实例名称", instance->name},
        {"状态", instance->status},
        {"申请者", instance->creator},
        {"存储空间", storageSs.str()},
        {"申请时长", formatDurationMonths(instance->duration)},
        {"申请时间", instance->createdAt}
    };
    Output::printDetailBox("申请详情", items);
    
    return 0;
}

int auditInstance(const CommandOptions& options) {
    std::string instanceId = options.getPositionalArg(0);
    std::string action = options.getOption("action");
    
    if (instanceId.empty()) {
        Output::printError("请提供实例编码");
        return 2;
    }
    if (action.empty()) {
        Output::printError("请提供审核操作 (--action): approve 或 reject");
        return 2;
    }
    if (action != "approve" && action != "reject") {
        Output::printError("审核操作必须是 'approve' 或 'reject'");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto instance = db.getDomainInstance(instanceId);
    if (!instance) {
        Output::printError("未找到实例: " + instanceId);
        return 5;
    }
    
    if (instance->status != "待审核") {
        Output::printError("实例 \"" + instance->name + "\" 状态为 \"" + instance->status + "\"，无法审核");
        return 7;
    }
    
    // Verify permission
    std::string currentUser = AuthCommands::getCurrentUser();
    auto domainDetail = db.getDomain(instance->domainPubKey);
    if (!domainDetail || domainDetail->creator != currentUser) {
        Output::printError("只有安全域创建者才能审核实例化申请");
        return 4;
    }
    
    std::string newStatus = (action == "approve") ? "已授权" : "已拒绝";

    // Direct API call
    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        std::string token;
        auto currentUserInfo = db.getUserByUsername(currentUser);
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }
        std::string instanceCode = instance->instanceCode.empty() ? std::to_string(instance->id) : instance->instanceCode;
        int isApproved = (action == "approve") ? 1 : 2;
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/instance/approve");
            return 1;
        }

        std::string encryptedDomainPriKey;
        if (action == "approve") {
            if (!domainDetail) {
                Output::printError("读取安全域信息失败");
                return 1;
            }
            if (domainDetail->privateKey.empty()) {
                Output::printError("读取安全域私钥失败: privateKey为空");
                return 1;
            }

            std::string authUserId;
            std::string resolveError;
            if (!resolveDomainCreatorAuthUserId(api, token, currentUser, *domainDetail,
                                                currentUserInfo.get(), authUserId, resolveError)) {
                Output::printError("查询安全域创建者失败: " + resolveError);
                return 1;
            }

            std::string encryptError;
            try {
                auto b_skey = ycrypto::hex_bytes(domainDetail->privateKey.c_str(),
                                                 domainDetail->privateKey.size()).as<ycrypto::bytes>();
                if (!EncryptUtils::encryptTextForAuthUserId(
                            std::string(reinterpret_cast<const char*>(b_skey.data()), b_skey.size()),
                            authUserId,
                            encryptedDomainPriKey,
                            encryptError)) {
                    Output::printError("加密安全域私钥失败: " + encryptError);
                    return 1;
                }
            } catch (const std::exception& e) {
                Output::printError("解析安全域私钥失败: " + std::string(e.what()));
                return 1;
            }
        }

        if (!api.approveInstance(token, instanceCode, isApproved, encryptedDomainPriKey)) {
            Output::printError("调用后端接口失败: 审核实例");
            return 1;
        }
    }

    if (!db.updateInstanceStatus(std::to_string(instance->id), newStatus)) {
        Output::printError("审核操作失败");
        return 1;
    }

    // Enqueue mutation to outbox
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    std::stringstream instPayload;
    instPayload << "{\"id\":\"" << JsonHelper::escapeJsonString(std::to_string(instance->id))
                << "\",\"status\":\"" << JsonHelper::escapeJsonString(newStatus) << "\"}";
    syncMgr.enqueueMutation("domain_instance", std::to_string(instance->id), "upsert", instPayload.str());
    
    std::cout << std::endl;
    if (action == "approve") {
        Output::printSuccess("实例化申请已通过！");
        std::cout << std::endl;
        std::cout << "实例 \"" << instance->name << "\" 状态已更新为: 已授权" << std::endl;
        std::cout << "申请者 \"" << instance->creator << "\" 现在可以启动该实例。" << std::endl;
    } else {
        Output::printSuccess("实例化申请已拒绝。");
        std::cout << std::endl;
        std::cout << "实例 \"" << instance->name << "\" 状态已更新为: 已拒绝" << std::endl;
    }
    
    return 0;
}

int exportDetail(const CommandOptions& options) {
    return showApplyDetailCommon(options, 2);
}

int auditExport(const CommandOptions& options) {
    return auditApplyCommon(options, 2);
}

int whitelistDetail(const CommandOptions& options) {
    return showApplyDetailCommon(options, 1);
}

int auditWhitelist(const CommandOptions& options) {
    return auditApplyCommon(options, 1);
}

void printHelp() {
    std::cout << "审核管理命令 (dv audit)" << std::endl;
    std::cout << std::endl;
    std::cout << "操作:" << std::endl;
    std::cout << "  list            查看待审核列表" << std::endl;
    std::cout << "  instance-detail 查看实例化申请详情" << std::endl;
    std::cout << "  instance        审核实例化申请" << std::endl;
    std::cout << "  whitelist-detail 查看进程白名单申请详情" << std::endl;
    std::cout << "  whitelist      审核进程白名单申请" << std::endl;
    std::cout << "  export-detail   查看导出申请详情" << std::endl;
    std::cout << "  export          审核导出申请" << std::endl;
    std::cout << std::endl;
    std::cout << "list 选项:" << std::endl;
    std::cout << "  --type <类型>   审核类型: instance/whitelist/export/all (默认)" << std::endl;
    std::cout << "  --domain <安全域> 筛选指定安全域" << std::endl;
    std::cout << std::endl;
    std::cout << "审核选项:" << std::endl;
    std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝)" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv audit list" << std::endl;
    std::cout << "  dv audit list --type instance" << std::endl;
    std::cout << "  dv audit instance-detail inst_12345" << std::endl;
    std::cout << "  dv audit instance inst_12345 --action approve" << std::endl;
    std::cout << "  dv audit whitelist-detail A17736720770637258" << std::endl;
    std::cout << "  dv audit whitelist A17736720770637258 --action approve" << std::endl;
    std::cout << "  dv audit export-detail A17735869339174558" << std::endl;
    std::cout << "  dv audit export A17735869339174558 --action reject" << std::endl;
}

void printActionHelp(const std::string& action) {
    if (action == "list") {
        std::cout << "查看待审核列表 (dv audit list)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit list [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --type <类型>     审核类型: instance/whitelist/export/all (默认: all)" << std::endl;
        std::cout << "  --domain <安全域> 筛选指定安全域" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit list" << std::endl;
        std::cout << "  dv audit list --type instance" << std::endl;
        std::cout << "  dv audit list --domain \"研发数据域\"" << std::endl;
    } else if (action == "instance-detail") {
        std::cout << "查看实例化申请详情 (dv audit instance-detail)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit instance-detail <实例编码>" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit instance-detail I17726096359687372" << std::endl;
    } else if (action == "instance") {
        std::cout << "审核实例化申请 (dv audit instance)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit instance <实例编码> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit instance inst_12345 --action approve" << std::endl;
        std::cout << "  dv audit instance inst_12345 --action reject" << std::endl;
    } else if (action == "whitelist-detail") {
        std::cout << "查看进程白名单申请详情 (dv audit whitelist-detail)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit whitelist-detail <申请编码>" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit whitelist-detail A17736720770637258" << std::endl;
    } else if (action == "whitelist") {
        std::cout << "审核进程白名单申请 (dv audit whitelist)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit whitelist <申请编码> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit whitelist A17736720770637258 --action approve" << std::endl;
        std::cout << "  dv audit whitelist A17736720770637258 --action reject" << std::endl;
    } else if (action == "export-detail") {
        std::cout << "查看导出申请详情 (dv audit export-detail)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit export-detail <申请编码>" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit export-detail A17735869339174558" << std::endl;
    } else if (action == "export") {
        std::cout << "审核导出申请 (dv audit export)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit export <申请编码> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit export A17735869339174558 --action approve" << std::endl;
        std::cout << "  dv audit export A17735869339174558 --action reject" << std::endl;
    } else {
        printHelp();
    }
}

} // namespace AuditCommands
