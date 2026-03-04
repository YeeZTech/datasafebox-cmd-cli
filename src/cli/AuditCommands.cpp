#include "AuditCommands.h"
#include "AuthCommands.h"
#include "db/Database.h"
#include "utils/TablePrinter.h"
#include "utils/Utils.h"
#include "utils/JsonHelper.h"
#include "net/ApiClient.h"
#include "net/SyncManager.h"
#include <chrono>
#include <iomanip>
#include <iostream>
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

long long generateNumericId() {
    auto now = std::chrono::time_point_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now());
    return now.time_since_epoch().count();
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
            table.setHeaders({"#", "实例名称", "实例ID", "申请者", "申请时长", "申请时间"});
            
            int idx = 1;
            for (const auto& inst : pendingInstances) {
                table.addRow({
                    std::to_string(idx++),
                    inst.name,
                    std::to_string(inst.id),
                    inst.creator,
                    inst.duration + "个月",
                    inst.createdAt
                });
            }
            table.print();
        }
    }
    
    // Export audit list
    if (typeFilter == "all" || typeFilter == "export") {
        auto pendingExports = db.getPendingExportsForCreator(currentUser);
        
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
                    std::to_string(exp.id),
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
    std::string instanceId = options.getPositionalArg(0);
    
    if (instanceId.empty()) {
        Output::printError("请提供实例ID");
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
        {"实例ID", std::to_string(instance->id)},
        {"实例名称", instance->name},
        {"状态", instance->status},
        {"申请者", instance->creator},
        {"存储空间", storageSs.str()},
        {"申请时长", instance->duration + "个月"},
        {"申请时间", instance->createdAt}
    };
    Output::printDetailBox("申请详情", items);
    
    return 0;
}

int auditInstance(const CommandOptions& options) {
    std::string instanceId = options.getPositionalArg(0);
    std::string action = options.getOption("action");
    
    if (instanceId.empty()) {
        Output::printError("请提供实例ID");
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
        } else if (!api.approveInstance(token, instanceCode, isApproved)) {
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
    
    // Send notification to applicant
    Message msg;
    msg.id = generateNumericId();
    msg.recipient = instance->creator;
    msg.time = Utils::getCurrentTimestamp();
    msg.read = false;
    int messageType = 0;
    
    if (action == "approve") {
        msg.content = "您的安全域实例化申请\"" + instance->name + "\"已被\"" + currentUser + "\"审核通过";
        msg.type = 11;
        messageType = 11;
    } else {
        msg.content = "您的安全域实例化申请\"" + instance->name + "\"已被\"" + currentUser + "\"拒绝";
        msg.type = 12;
        messageType = 12;
    }
    
    // Direct API call: notify applicant
    if (api.enabled()) {
        std::string token;
        auto currentUserInfo = db.getUserByUsername(currentUser);
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }

        std::string recipientUserId;
        auto recipientInfo = db.getUserByUsername(instance->creator);
        if (recipientInfo) {
            recipientUserId = std::to_string(recipientInfo->id);
        }

        std::string domainCode;
        if (domainDetail) {
            domainCode = domainDetail->domainCode.empty() ? domainDetail->publicKey : domainDetail->domainCode;
        }

        std::string instanceCode = instance->instanceCode.empty() ? std::to_string(instance->id) : instance->instanceCode;

        if (token.empty() || recipientUserId.empty() || domainCode.empty()) {
            Output::printError("未获取到必要参数，无法调用 /api/message/add");
            return 1;
        }
        auto addResult = api.addMessage(messageType, domainCode, recipientUserId, {}, instanceCode, token);
        if (!addResult.ok) {
            Output::printError("调用后端接口失败: 发送通知消息");
            return 1;
        }
        msg.messageCode = addResult.messageCode;
    }

    db.addMessage(msg);
    
    std::stringstream msgPayload;
    msgPayload << "{\"id\":\"" << JsonHelper::escapeJsonString(std::to_string(msg.id))
               << "\",\"recipient\":\"" << JsonHelper::escapeJsonString(msg.recipient)
               << "\",\"messageCode\":\"" << JsonHelper::escapeJsonString(msg.messageCode)
               << "\",\"content\":\"" << JsonHelper::escapeJsonString(msg.content)
               << "\",\"type\":" << msg.type
               << ",\"time\":\"" << JsonHelper::escapeJsonString(msg.time)
               << "\",\"read\":0}";
    syncMgr.enqueueMutation("message", std::to_string(msg.id), "upsert", msgPayload.str());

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
    std::string exportId = options.getPositionalArg(0);
    
    if (exportId.empty()) {
        Output::printError("请提供申请编号");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto request = db.getExporAudit(exportId);
    if (!request) {
        Output::printError("未找到导出申请: " + exportId);
        return 5;
    }
    
    auto instance = db.getDomainInstance(request->instanceId);
    if (!instance) {
        Output::printError("无法获取实例信息");
        return 5;
    }
    
    // Verify permission
    std::string currentUser = AuthCommands::getCurrentUser();
    auto domainDetail = db.getDomain(instance->domainPubKey);
    if (!domainDetail || domainDetail->creator != currentUser) {
        Output::printError("您没有权限查看此导出申请的详情");
        return 4;
    }
    
    std::cout << std::endl;
    std::cout << "文件导出申请详情" << std::endl;
    
    std::vector<std::pair<std::string, std::string>> items = {
        {"申请编号", std::to_string(request->id)},
        {"状态", request->status},
        {"申请方", request->applicant.empty() ? instance->creator : request->applicant},
        {"申请时间", request->applyTime},
        {"文件数量", std::to_string(request->fileCount)},
        {"文件大小", Output::formatFileSize(request->totalFileSize)},
        {"导出原因", request->reason.empty() ? "-" : request->reason}
    };
    Output::printDetailBox("申请详情", items);
    
    std::cout << std::endl << "申请导出的文件:" << std::endl;
    for (size_t i = 0; i < request->fileItems.size(); ++i) {
        std::cout << "  " << (i + 1) << ". " << request->fileItems[i].fileName
                  << " (" << request->fileItems[i].filePath << ")" << std::endl;
    }
    
    return 0;
}

int auditExport(const CommandOptions& options) {
    std::string exportId = options.getPositionalArg(0);
    std::string action = options.getOption("action");
    
    if (exportId.empty()) {
        Output::printError("请提供申请编号");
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
    
    auto request = db.getExporAudit(exportId);
    if (!request) {
        Output::printError("未找到导出申请: " + exportId);
        return 5;
    }
    
    if (request->status != "待审核") {
        Output::printError("导出申请 \"" + exportId + "\" 状态为 \"" + request->status + "\"，无法审核");
        return 7;
    }
    
    auto instance = db.getDomainInstance(request->instanceId);
    if (!instance) {
        Output::printError("无法获取实例信息");
        return 5;
    }
    
    // Verify permission
    std::string currentUser = AuthCommands::getCurrentUser();
    auto domainDetail = db.getDomain(instance->domainPubKey);
    if (!domainDetail || domainDetail->creator != currentUser) {
        Output::printError("只有安全域创建者才能审核导出申请");
        return 4;
    }
    
    std::string newStatus = (action == "approve") ? "已授权" : "已拒绝";
    bool isWhitelistApply = (request->applyType == 1);

    if (action == "approve") {
        std::string kernelErr;
        if (request->applyType == 1) {
            if (!approveWhitelistToKernel(*instance, *request, kernelErr)) {
                Output::printError("调用内核进程白名单接口失败: " + kernelErr);
                return 1;
            }
        } else if (request->applyType == 2) {
            if (!approveExportFilesToKernel(*request, kernelErr)) {
                Output::printError("调用内核文件白名单接口失败: " + kernelErr);
                return 1;
            }
        }
    }
    
    // Direct API call
    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        std::string token;
        auto currentUserInfo = db.getUserByUsername(currentUser);
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }
        std::string applyCode = request->applyCode.empty() ? exportId : request->applyCode;
        std::string fileCode;
        if (!request->fileItems.empty()) {
            for (const auto& item : request->fileItems) {
                if (!item.fileCode.empty()) {
                    fileCode = item.fileCode;
                    break;
                }
            }
        }
        if (fileCode.empty()) {
            Output::printError("未获取到后端返回的fileCode，无法调用 /api/instanceApply/approve");
            return 1;
        }
        int isApproved = (action == "approve") ? 1 : 2;
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/instanceApply/approve");
            return 1;
        }
        if (!api.approveInstanceApply(token, applyCode, fileCode, isApproved, "", "")) {
            Output::printError("调用后端接口失败: 审核导出申请");
            return 1;
        }
    }

    if (!db.updateExporAuditStatus(exportId, newStatus)) {
        Output::printError("审核操作失败");
        return 1;
    }

    // Enqueue mutation to outbox
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    std::stringstream auditPayload;
    auditPayload << "{\"id\":\"" << JsonHelper::escapeJsonString(exportId)
                 << "\",\"status\":\"" << JsonHelper::escapeJsonString(newStatus) << "\"}";
    syncMgr.enqueueMutation("export_audit", exportId, "upsert", auditPayload.str());
    
    // Send notification to applicant
    Message msg;
    msg.id = generateNumericId();
    msg.recipient = instance->creator;
    msg.time = Utils::getCurrentTimestamp();
    msg.read = false;
    int messageType = 0;
    std::string applyLabel = isWhitelistApply ? "白名单申请" : "文件导出申请";
    
    if (action == "approve") {
        messageType = isWhitelistApply ? 31 : 21;
        msg.content = "您的" + applyLabel + "\"" + exportId + "\"已被\"" + currentUser + "\"审核通过";
        msg.type = messageType;
    } else {
        messageType = isWhitelistApply ? 32 : 22;
        msg.content = "您的" + applyLabel + "\"" + exportId + "\"已被\"" + currentUser + "\"拒绝";
        msg.type = messageType;
    }
    
    // Notify applicant via /api/message/add (export approve/reject: 21/22; whitelist approve/reject: 31/32)
    if (api.enabled()) {
        std::string token;
        auto currentUserInfo = db.getUserByUsername(currentUser);
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }

        std::string recipientUserId;
        auto recipientInfo = db.getUserByUsername(instance->creator);
        if (recipientInfo) {
            recipientUserId = std::to_string(recipientInfo->id);
        }

        std::string domainCode = domainDetail->domainCode.empty() ? domainDetail->publicKey : domainDetail->domainCode;
        std::string instanceCode = instance->instanceCode.empty() ? std::to_string(instance->id) : instance->instanceCode;
        std::vector<std::string> fileCodes;
        for (const auto& item : request->fileItems) {
            if (!item.fileCode.empty()) {
                fileCodes.push_back(item.fileCode);
            }
        }

        if (token.empty() || recipientUserId.empty() || domainCode.empty()) {
            Output::printError("未获取到必要参数，无法调用 /api/message/add");
            return 1;
        }
        if (!isWhitelistApply && fileCodes.empty()) {
            Output::printError("未获取到fileCode，无法调用 /api/message/add");
            return 1;
        }
        auto addResult = api.addMessage(messageType, domainCode, recipientUserId, fileCodes, instanceCode, token);
        if (!addResult.ok) {
            Output::printError("调用后端接口失败: 发送通知消息");
            return 1;
        }
        msg.messageCode = addResult.messageCode;
    }

    db.addMessage(msg);
    
    std::stringstream msgPayload;
    msgPayload << "{\"id\":\"" << JsonHelper::escapeJsonString(std::to_string(msg.id))
               << "\",\"recipient\":\"" << JsonHelper::escapeJsonString(msg.recipient)
               << "\",\"messageCode\":\"" << JsonHelper::escapeJsonString(msg.messageCode)
               << "\",\"content\":\"" << JsonHelper::escapeJsonString(msg.content)
               << "\",\"type\":" << msg.type
               << ",\"time\":\"" << JsonHelper::escapeJsonString(msg.time)
               << "\",\"read\":0}";
    syncMgr.enqueueMutation("message", std::to_string(msg.id), "upsert", msgPayload.str());

    std::cout << std::endl;
    if (action == "approve") {
        Output::printSuccess(applyLabel + "已通过！");
        std::cout << std::endl;
        std::cout << "申请编号 \"" << exportId << "\" 状态已更新为: 已授权" << std::endl;
        if (!isWhitelistApply) {
            std::cout << "申请者 \"" << instance->creator << "\" 现在可以导出相关文件。" << std::endl;
        }
    } else {
        Output::printSuccess(applyLabel + "已拒绝。");
        std::cout << std::endl;
        std::cout << "申请编号 \"" << exportId << "\" 状态已更新为: 已拒绝" << std::endl;
    }
    
    return 0;
}

void printHelp() {
    std::cout << "审核管理命令 (dv audit)" << std::endl;
    std::cout << std::endl;
    std::cout << "操作:" << std::endl;
    std::cout << "  list            查看待审核列表" << std::endl;
    std::cout << "  instance-detail 查看实例化申请详情" << std::endl;
    std::cout << "  instance        审核实例化申请" << std::endl;
    std::cout << "  export-detail   查看导出申请详情" << std::endl;
    std::cout << "  export          审核导出申请" << std::endl;
    std::cout << std::endl;
    std::cout << "list 选项:" << std::endl;
    std::cout << "  --type <类型>   审核类型: instance/export/all (默认)" << std::endl;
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
    std::cout << "  dv audit export-detail E1705312345" << std::endl;
    std::cout << "  dv audit export E1705312345 --action reject" << std::endl;
}

void printActionHelp(const std::string& action) {
    if (action == "list") {
        std::cout << "查看待审核列表 (dv audit list)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit list [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --type <类型>     审核类型: instance/export/all (默认: all)" << std::endl;
        std::cout << "  --domain <安全域> 筛选指定安全域" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit list" << std::endl;
        std::cout << "  dv audit list --type instance" << std::endl;
        std::cout << "  dv audit list --domain \"研发数据域\"" << std::endl;
    } else if (action == "instance-detail") {
        std::cout << "查看实例化申请详情 (dv audit instance-detail)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit instance-detail <实例ID>" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit instance-detail inst_12345" << std::endl;
    } else if (action == "instance") {
        std::cout << "审核实例化申请 (dv audit instance)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit instance <实例ID> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit instance inst_12345 --action approve" << std::endl;
        std::cout << "  dv audit instance inst_12345 --action reject" << std::endl;
    } else if (action == "export-detail") {
        std::cout << "查看导出申请详情 (dv audit export-detail)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit export-detail <申请编号>" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit export-detail E1705312345" << std::endl;
    } else if (action == "export") {
        std::cout << "审核导出申请 (dv audit export)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv audit export <申请编号> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --action <操作>  审核操作: approve (同意) / reject (拒绝) (必填)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv audit export E1705312345 --action approve" << std::endl;
        std::cout << "  dv audit export E1705312345 --action reject" << std::endl;
    } else {
        printHelp();
    }
}

} // namespace AuditCommands
