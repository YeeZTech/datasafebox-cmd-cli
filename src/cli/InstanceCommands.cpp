#include "InstanceCommands.h"
#include "AuthCommands.h"
#include "db/Database.h"
#include "utils/TablePrinter.h"
#include "utils/Utils.h"
#include "utils/JsonHelper.h"
#include "crypto/EncryptUtils.h"
#include "net/ApiClient.h"
#include "net/SyncManager.h"
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <locale>
#include <memory>
#include <sstream>
#include <map>
#include <set>
#include <vector>

#include <toolkit/terminus.h>
#include <crypto/stdeth.h>
#include <core/byte.h>

#if defined(PLATFORM_LINUX)
#include "trammel_dev.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <limits.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {
const char* kTrammelDomainIdKey = "trammel_domain_id";
const char* kForwardedSkeyKey = "forwarded_skey";

std::string exportApplyStatusFromBackend(int isApproved) {
    switch (isApproved) {
        case 0: return "待审核";
        case 1: return "已授权";
        case 2: return "已拒绝";
        default: return "";
    }
}

int mergeApplyApprovalStatus(int current, int next) {
    if (current < 0) {
        return next;
    }
    if (current == 0 || next == 0) {
        return 0;
    }
    if (current == 2 || next == 2) {
        return 2;
    }
    return 1;
}

bool isNullLiteral(const std::string& value) {
    return value == "null";
}

void refreshApplyAuditFromBackend(Database& db,
                                  ApiClient::Client& api,
                                  const std::string& token,
                                  ExporAudit& audit,
                                  const std::string& applyLabel) {
    if (audit.applyCode.empty()) {
        return;
    }

    auto filesResult = api.listInstanceApplyFiles(token, audit.applyCode, 1, -1);
    if (!filesResult.ok) {
        Output::printWarning("调用 /api/instanceApply/files 失败，使用本地" + applyLabel + "状态: " +
                             audit.applyCode);
        return;
    }

    int aggregatedStatus = -1;
    bool fileItemsChanged = false;
    for (const auto& item : filesResult.items) {
        aggregatedStatus = mergeApplyApprovalStatus(aggregatedStatus, item.isApproved);
        if (item.fileCode.empty() || item.approveSign.empty() || isNullLiteral(item.approveSign)) {
            continue;
        }
        for (auto& fileItem : audit.fileItems) {
            if (fileItem.fileCode == item.fileCode && fileItem.approveSig.empty()) {
                fileItem.approveSig = item.approveSign;
                fileItemsChanged = true;
                break;
            }
        }
    }

    std::string refreshedStatus = exportApplyStatusFromBackend(aggregatedStatus);
    if (!refreshedStatus.empty() && refreshedStatus != audit.status) {
        if (!db.updateExporAuditStatus(std::to_string(audit.id), refreshedStatus)) {
            Output::printWarning("更新本地" + applyLabel + "状态失败: " + audit.applyCode);
        } else {
            audit.status = refreshedStatus;
        }
    }
    if (fileItemsChanged) {
        if (!db.updateExporAuditFileItems(std::to_string(audit.id), audit.fileItems)) {
            Output::printWarning("更新本地" + applyLabel + " approveSign 失败: " + audit.applyCode);
        }
    }
}

std::string buildAclJson(const std::vector<ApiClient::Client::ApplyFile>& files) {
    std::stringstream ss;
    ss.imbue(std::locale::classic());
    ss << "[";
    for (size_t i = 0; i < files.size(); ++i) {
        if (i > 0) ss << ",";
        const auto& f = files[i];
        ss << "{"
           << "\"file_code\":\"" << JsonHelper::escapeJsonString(f.fileCode) << "\","
           << "\"file_name\":\"" << JsonHelper::escapeJsonString(f.fileName) << "\","
           << "\"file_path\":\"" << JsonHelper::escapeJsonString(f.filePath) << "\","
           << "\"file_hash\":\"" << JsonHelper::escapeJsonString(f.fileHash) << "\","
           << "\"file_size\":" << f.fileSize
           << "}";
    }
    ss << "]";
    return ss.str();
}

std::vector<ApiClient::Client::ApplyFile> parseAclFiles(const std::string& aclJson) {
    std::vector<ApiClient::Client::ApplyFile> files;
    if (aclJson.empty()) return files;
    auto items = JsonHelper::parseJsonArray(aclJson);
    for (const auto& item : items) {
        ApiClient::Client::ApplyFile f;
        auto itCode = item.find("file_code");
        if (itCode != item.end()) f.fileCode = itCode->second;
        auto itName = item.find("file_name");
        if (itName != item.end()) f.fileName = itName->second;
        auto itPath = item.find("file_path");
        if (itPath != item.end()) f.filePath = itPath->second;
        auto itHash = item.find("file_hash");
        if (itHash != item.end()) f.fileHash = itHash->second;
        auto itSize = item.find("file_size");
        if (itSize != item.end() && !itSize->second.empty()) {
            try { f.fileSize = std::stoll(itSize->second); } catch (...) {}
        }
        if (!f.filePath.empty()) {
            files.push_back(f);
        }
    }
    return files;
}

bool buildApplyFileFromPath(const std::string& filePath,
                            ApiClient::Client::ApplyFile& applyFile,
                            std::string& error) {
    error.clear();
    if (!Utils::fileExists(filePath)) {
        error = "文件不存在: " + filePath;
        return false;
    }

    long long size = Utils::getFileSize(filePath);
    if (size < 0) {
        error = "无法获取文件大小: " + filePath;
        return false;
    }

    std::string hash = Utils::sha256File(filePath);
    if (hash.empty()) {
        error = "计算文件hash失败: " + filePath;
        return false;
    }

    applyFile.fileName = Utils::getFileName(filePath);
    applyFile.filePath = filePath;
    applyFile.fileHash = hash;
    applyFile.fileSize = size;
    return true;
}

struct WhitelistApplyFilesResult {
    bool ok = false;
    std::vector<ApiClient::Client::ApplyFile> files;
    std::vector<std::string> skippedVirtualDeps;
    std::string error;
};

#if defined(PLATFORM_LINUX)
bool resolveWhitelistRealPath(const std::string& path,
                              std::string& resolvedPath,
                              std::string& error) {
    error.clear();
    char resolved[PATH_MAX] = {0};
    if (!realpath(path.c_str(), resolved)) {
        error = "解析真实路径失败: " + path + ": " + std::string(std::strerror(errno));
        return false;
    }
    resolvedPath = Utils::normalizePath(resolved);
    return true;
}

bool runLddCommand(const std::string& path,
                   std::string& output,
                   int& exitCode,
                   std::string& error) {
    output.clear();
    exitCode = -1;
    error.clear();

    const char* lddPath = "/usr/bin/ldd";
    if (!Utils::fileExists(lddPath)) {
        error = "未找到 /usr/bin/ldd";
        return false;
    }

    int pipefd[2] = {-1, -1};
    if (pipe(pipefd) != 0) {
        error = "创建管道失败: " + std::string(std::strerror(errno));
        return false;
    }

    pid_t pid = fork();
    if (pid < 0) {
        int savedErrno = errno;
        close(pipefd[0]);
        close(pipefd[1]);
        error = "创建子进程失败: " + std::string(std::strerror(savedErrno));
        return false;
    }

    if (pid == 0) {
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[0]);
        close(pipefd[1]);
        execl(lddPath, "ldd", "--", path.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }

    close(pipefd[1]);
    char buffer[4096];
    while (true) {
        ssize_t count = read(pipefd[0], buffer, sizeof(buffer));
        if (count > 0) {
            output.append(buffer, static_cast<size_t>(count));
            continue;
        }
        if (count == 0) {
            break;
        }
        if (errno == EINTR) {
            continue;
        }

        int savedErrno = errno;
        close(pipefd[0]);
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
        error = "读取 /usr/bin/ldd 输出失败: " + std::string(std::strerror(savedErrno));
        return false;
    }
    close(pipefd[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            error = "等待 /usr/bin/ldd 结束失败: " + std::string(std::strerror(errno));
            return false;
        }
    }

    if (WIFEXITED(status)) {
        exitCode = WEXITSTATUS(status);
    } else {
        error = "/usr/bin/ldd 异常退出";
        return false;
    }
    return true;
}

std::string extractLddPathToken(const std::string& text) {
    std::string token = Utils::trim(text);
    size_t markerPos = token.find(" (");
    if (markerPos == std::string::npos) {
        markerPos = token.find_first_of(" \t");
    }
    if (markerPos != std::string::npos) {
        token = token.substr(0, markerPos);
    }
    return Utils::trim(token);
}

void appendUniqueEntry(std::vector<std::string>& values,
                       std::set<std::string>& seen,
                       const std::string& value) {
    if (!value.empty() && seen.insert(value).second) {
        values.push_back(value);
    }
}

bool collectLinuxDynamicDependencyPaths(const std::string& executablePath,
                                        std::vector<std::string>& dependencyPaths,
                                        std::vector<std::string>& skippedVirtualDeps,
                                        std::string& error) {
    dependencyPaths.clear();
    skippedVirtualDeps.clear();
    error.clear();

    std::string lddOutput;
    int exitCode = 0;
    if (!runLddCommand(executablePath, lddOutput, exitCode, error)) {
        return false;
    }

    bool noDependencyExecutable = false;
    std::set<std::string> skippedSeen;
    std::stringstream ss(lddOutput);
    std::string rawLine;
    while (std::getline(ss, rawLine)) {
        if (!rawLine.empty() && rawLine.back() == '\r') {
            rawLine.pop_back();
        }

        std::string line = Utils::trim(rawLine);
        if (line.empty()) {
            continue;
        }
        if (line.rfind("ldd:", 0) == 0) {
            continue;
        }

        if (line.find("not a dynamic executable") != std::string::npos ||
            line.find("statically linked") != std::string::npos) {
            noDependencyExecutable = true;
            continue;
        }

        size_t notFoundPos = line.find("=> not found");
        if (notFoundPos != std::string::npos) {
            std::string depName = Utils::trim(line.substr(0, notFoundPos));
            error = "动态依赖未找到: " + (depName.empty() ? line : depName);
            return false;
        }

        std::string candidatePath;
        size_t arrowPos = line.find("=>");
        if (arrowPos != std::string::npos) {
            std::string depName = Utils::trim(line.substr(0, arrowPos));
            std::string right = Utils::trim(line.substr(arrowPos + 2));
            if (!right.empty() && right[0] == '/') {
                candidatePath = extractLddPathToken(right);
            } else {
                appendUniqueEntry(skippedVirtualDeps, skippedSeen, depName.empty() ? line : depName);
                continue;
            }
        } else if (!line.empty() && line[0] == '/') {
            candidatePath = extractLddPathToken(line);
        } else {
            std::string virtualName = line;
            size_t markerPos = virtualName.find(" (");
            if (markerPos != std::string::npos) {
                virtualName = virtualName.substr(0, markerPos);
            }
            appendUniqueEntry(skippedVirtualDeps, skippedSeen, Utils::trim(virtualName));
            continue;
        }

        std::string resolvedDepPath;
        if (!resolveWhitelistRealPath(candidatePath, resolvedDepPath, error)) {
            return false;
        }
        dependencyPaths.push_back(resolvedDepPath);
    }

    if (exitCode != 0 && !noDependencyExecutable) {
        error = "调用 /usr/bin/ldd 失败(exitCode=" + std::to_string(exitCode) + ")";
        std::string outputSummary = Utils::trim(lddOutput);
        if (!outputSummary.empty()) {
            error += ": " + outputSummary;
        }
        return false;
    }

    return true;
}
#endif

WhitelistApplyFilesResult buildWhitelistApplyFiles(const std::string& mainPath,
                                                   const ApiClient::Client::ApplyFile& mainAclFile) {
    WhitelistApplyFilesResult result;

    ApiClient::Client::ApplyFile mainApplyFile = mainAclFile;
#if defined(PLATFORM_LINUX)
    std::string resolvedMainPath;
    if (!resolveWhitelistRealPath(mainPath, resolvedMainPath, result.error)) {
        return result;
    }
    mainApplyFile.filePath = resolvedMainPath;
    mainApplyFile.fileName = Utils::getFileName(resolvedMainPath);
#endif

    result.files.push_back(mainApplyFile);

    std::set<std::string> seenPaths;
    seenPaths.insert(mainApplyFile.filePath);

#if defined(PLATFORM_LINUX)
    std::vector<std::string> dependencyPaths;
    if (!collectLinuxDynamicDependencyPaths(mainApplyFile.filePath,
                                            dependencyPaths,
                                            result.skippedVirtualDeps,
                                            result.error)) {
        return result;
    }

    for (const auto& dependencyPath : dependencyPaths) {
        if (!seenPaths.insert(dependencyPath).second) {
            continue;
        }

        ApiClient::Client::ApplyFile dependencyFile;
        if (!buildApplyFileFromPath(dependencyPath, dependencyFile, result.error)) {
            return result;
        }
        result.files.push_back(dependencyFile);
    }
#endif

    result.ok = true;
    return result;
}

void updateWhitelistFromAcl(DomainInstance& instance, const std::vector<ApiClient::Client::ApplyFile>& files) {
    instance.whitelist.clear();
    for (const auto& f : files) {
        if (!f.filePath.empty()) {
            instance.whitelist.push_back(f.filePath);
        }
    }
}

std::string buildSimpleJsonObject(const std::map<std::string, std::string>& kv) {
    std::stringstream ss;
    ss << "{";
    bool first = true;
    for (const auto& item : kv) {
        if (!first) {
            ss << ",";
        }
        first = false;
        ss << "\"" << JsonHelper::escapeJsonString(item.first) << "\":"
           << "\"" << JsonHelper::escapeJsonString(item.second) << "\"";
    }
    ss << "}";
    return ss.str();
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

std::string withTrammelDomainId(const std::string& extra, int domainId) {
    std::map<std::string, std::string> obj;
    if (!extra.empty()) {
        obj = JsonHelper::parseJsonObject(extra);
    }
    obj[kTrammelDomainIdKey] = std::to_string(domainId);
    return buildSimpleJsonObject(obj);
}

std::string withForwardedSkey(const std::string& extra, const std::string& forwardedSkey) {
    std::map<std::string, std::string> obj;
    if (!extra.empty()) {
        obj = JsonHelper::parseJsonObject(extra);
    }
    obj[kForwardedSkeyKey] = forwardedSkey;
    return buildSimpleJsonObject(obj);
}

bool resolveDomainCreatorAuthUserId(ApiClient::Client& api,
                                            const std::string& token,
                                            const Domain& domain,
                                            std::string& authUserId,
                                            std::string& error) {
    authUserId.clear();
    error.clear();

    if (token.empty()) {
        error = "token为空";
        return false;
    }
    if (domain.creator.empty()) {
        error = "安全域创建者为空";
        return false;
    }

    auto searchResult = api.userSearch(token, domain.creator);
    if (!searchResult.ok) {
        error = searchResult.error.empty() ? "调用 /api/user/searchUserByName 失败" : searchResult.error;
        return false;
    }
    if (!searchResult.info.exist) {
        error = "未找到安全域创建者信息: " + domain.creator;
        return false;
    }
    if (searchResult.info.authUserId.empty()) {
        error = "安全域创建者缺少authUserId";
        return false;
    }
    if (domain.domainCode.empty()) {
        error = "安全域缺少domainCode";
        return false;
    }

    authUserId = searchResult.info.authUserId + domain.domainCode;
    return true;
}
struct TrammelResult {
    bool ok = false;
    int domainId = 0;
    std::string error;
};

#if defined(PLATFORM_LINUX)
bool parseSha256Hex(const std::string& hashHex,
                    unsigned char out[TRAMMEL_HASH_LEN],
                    std::string& error) {
    error.clear();

    std::string normalizedHash = EncryptUtils::stripHexPrefix(hashHex);
    if (normalizedHash.size() != TRAMMEL_HASH_LEN * 2) {
        error = "文件hash长度无效";
        return false;
    }

    for (size_t i = 0; i < TRAMMEL_HASH_LEN; ++i) {
        try {
            out[i] = static_cast<unsigned char>(
                std::stoul(normalizedHash.substr(i * 2, 2), nullptr, 16));
        } catch (...) {
            error = "文件hash不是有效的十六进制";
            return false;
        }
    }

    return true;
}

bool verifyApproveSignatureDirect(const std::string& approveSigHex,
                                  const std::string& fileHashHex,
                                  const std::string& publicKeyHex,
                                  std::string& error) {
    error.clear();

    if (approveSigHex.empty()) {
        error = "approve_sig为空";
        return false;
    }
    if (fileHashHex.empty()) {
        error = "file_hash为空";
        return false;
    }
    if (publicKeyHex.empty()) {
        error = "public_key为空";
        return false;
    }

    try {
        auto cryptoPtr = std::make_shared<ycrypto::crypto_pack_t<ycrypto::eth_crypto>>();
        std::string normalizedSig = EncryptUtils::stripHexPrefix(approveSigHex);
        std::string normalizedFileHash = EncryptUtils::stripHexPrefix(fileHashHex);
        std::string normalizedPublicKey = EncryptUtils::stripHexPrefix(publicKeyHex);

        ycrypto::bytes signatureBytes =
            ycrypto::hex_bytes(normalizedSig.c_str(), normalizedSig.size()).as<ycrypto::bytes>();
        ycrypto::bytes fileHashBytes =
            ycrypto::hex_bytes(normalizedFileHash.c_str(), normalizedFileHash.size()).as<ycrypto::bytes>();
        ycrypto::bytes publicKeyBytes =
            ycrypto::hex_bytes(normalizedPublicKey.c_str(), normalizedPublicKey.size()).as<ycrypto::bytes>();

        if (signatureBytes.empty()) {
            error = "approve_sig解析结果为空";
            return false;
        }
        if (fileHashBytes.empty()) {
            error = "file_hash解析结果为空";
            return false;
        }
        if (publicKeyBytes.empty()) {
            error = "public_key解析结果为空";
            return false;
        }
        if (!ycrypto::verify_message_signature(cryptoPtr.get(),
                                               signatureBytes,
                                               fileHashBytes,
                                               publicKeyBytes)) {
            error = "签名验证不通过";
            return false;
        }
        return true;
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

TrammelResult trammelAddDomain(const std::string& path) {
    TrammelResult result;
    if (path.empty()) {
        result.error = "安全域磁盘路径为空";
        return result;
    }
    if (path.size() >= TRAMMEL_PATH_MAX) {
        result.error = "安全域磁盘路径过长";
        return result;
    }

    int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        result.error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
        return result;
    }

    struct trammel_ioctl_add_domain req {};
    req.path_len = static_cast<__u32>(path.size());
    std::memcpy(req.path, path.data(), path.size());

    int rc = ioctl(fd, TRAMMEL_IOCTL_ADD_DOMAIN, &req);
    int savedErrno = errno;
    close(fd);
    if (rc <= 0) {
        result.error = "调用 TRAMMEL_IOCTL_ADD_DOMAIN 失败: " + std::string(std::strerror(savedErrno));
        return result;
    }

    result.ok = true;
    result.domainId = rc;
    return result;
}

TrammelResult trammelRemoveDomain(int domainId) {
    TrammelResult result;
    if (domainId <= 0) {
        result.error = "内核域ID无效";
        return result;
    }

    int fd = open("/dev/trammel", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        result.error = "打开 /dev/trammel 失败: " + std::string(std::strerror(errno));
        return result;
    }

    struct trammel_ioctl_remove_domain req {};
    req.domain_id = static_cast<__s32>(domainId);
    int rc = ioctl(fd, TRAMMEL_IOCTL_REMOVE_DOMAIN, &req);
    int savedErrno = errno;
    close(fd);
    if (rc != 0 && savedErrno != ESRCH) {
        result.error = "调用 TRAMMEL_IOCTL_REMOVE_DOMAIN 失败: " + std::string(std::strerror(savedErrno));
        return result;
    }

    result.ok = true;
    return result;
}

bool addFileWhitelistByIoctl(const std::string& path,
                             const std::string& hashHex,
                             std::string& error) {
    error.clear();
    if (path.empty()) {
        error = "文件路径为空";
        return false;
    }
    if (path.size() >= TRAMMEL_PATH_MAX) {
        error = "文件路径过长";
        return false;
    }

    unsigned char hashBytes[TRAMMEL_HASH_LEN] = {0};
    if (!parseSha256Hex(hashHex, hashBytes, error)) {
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
        error = "调用 TRAMMEL_IOCTL_ADD_WHITELIST 失败: " + std::string(std::strerror(savedErrno));
        return false;
    }
    return true;
}

bool addProcWhitelistByIoctl(int domainId,
                             const std::string& path,
                             const std::string& hashHex,
                             std::string& error) {
    error.clear();
    if (domainId <= 0) {
        error = "内核domain_id无效";
        return false;
    }
    if (path.empty()) {
        error = "进程白名单路径为空";
        return false;
    }
    if (path.size() >= TRAMMEL_PATH_MAX) {
        error = "进程白名单路径过长";
        return false;
    }

    unsigned char hashBytes[TRAMMEL_HASH_LEN] = {0};
    if (!parseSha256Hex(hashHex, hashBytes, error)) {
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
        error = "调用 TRAMMEL_IOCTL_ADD_PROC_WHITELIST 失败: " + std::string(std::strerror(savedErrno));
        return false;
    }
    return true;
}
#else
TrammelResult trammelAddDomain(const std::string&) {
    return TrammelResult{true, 0, ""};
}

TrammelResult trammelRemoveDomain(int) {
    return TrammelResult{true, 0, ""};
}

bool addFileWhitelistByIoctl(const std::string&, const std::string&, std::string&) {
    return true;
}

bool addProcWhitelistByIoctl(int, const std::string&, const std::string&, std::string&) {
    return true;
}
#endif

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

std::string payerFromPayType(int payType) {
    if (payType == 1) return "创建者";
    if (payType == 2) return "使用者";
    return "";
}

bool isInstanceMissingOnBackend(const ApiClient::Client::InstanceDetailResult& detailResult) {
    return !detailResult.ok &&
           detailResult.resultCode == 400 &&
           detailResult.resultDesc.find("实例不存在") != std::string::npos;
}

bool updateExistingInstanceStatus(Database& db,
                                  const DomainInstance& local,
                                  const std::string& status,
                                  std::string& error) {
    if (local.id <= 0) {
        error = "本地实例记录无效";
        return false;
    }
    if (status.empty() || local.status == status) {
        return true;
    }
    if (!db.updateInstanceStatus(std::to_string(local.id), status)) {
        error = "更新本地实例状态失败: " +
                (local.instanceCode.empty() ? std::to_string(local.id) : local.instanceCode);
        return false;
    }
    return true;
}

void deleteStaleLocalInstance(Database& db, const DomainInstance& instance) {
    const std::string instanceId = std::to_string(instance.id);
    if (!db.deleteInstance(instanceId)) {
        std::cerr << "删除本地不存在的实例缓存失败: "
                  << (instance.instanceCode.empty() ? instanceId : instance.instanceCode)
                  << std::endl;
    }
}

bool syncCreatorDomainsForInstanceList(Database& db,
                                       ApiClient::Client& api,
                                       const std::string& currentUser,
                                       const std::string& token,
                                       std::vector<std::pair<std::string, int>>& syncedDomains,
                                       std::string& error) {
    syncedDomains.clear();
    std::map<std::string, int> domainTypeByPubKey;

    for (int creatorType : {1, 2}) {
        auto listResult = api.listDomains(token, 1, -1, creatorType);
        if (!listResult.ok) {
            error = "调用 /api/domain/list 失败(creatorType=" + std::to_string(creatorType) + ")";
            if (!listResult.error.empty()) {
                error += ": " + listResult.error;
            }
            return false;
        }

        for (const auto& remote : listResult.domains) {
            if (remote.domainPubKey.empty()) {
                continue;
            }

            auto typeIt = domainTypeByPubKey.find(remote.domainPubKey);
            if (typeIt == domainTypeByPubKey.end()) {
                domainTypeByPubKey[remote.domainPubKey] = creatorType;
            } else if (typeIt->second != 1 && creatorType == 1) {
                // If a domain appears in both sets, treat it as creator-owned.
                typeIt->second = 1;
            }

            Domain domain;
            bool hasExisting = false;
            auto existingDetail = db.getDomain(remote.domainPubKey);
            if (existingDetail) {
                domain = *existingDetail;
                hasExisting = true;
            } else {
                auto existing = db.findDomainByIdentifier(remote.domainPubKey);
                if (existing) {
                    domain = *existing;
                    hasExisting = true;
                }
            }

            if (!hasExisting || domain.id <= 0) {
                domain.id = 0;
            }
            domain.publicKey = remote.domainPubKey;
            domain.domainCode = remote.domainCode;
            if (!remote.domainName.empty()) {
                domain.name = remote.domainName;
            }
            if (remote.domainStatus == 1) {
                domain.status = "运行中";
            } else if (remote.domainStatus == 0) {
                domain.status = "已关闭";
            } else {
                domain.status = "未知";
            }
            if (domain.createdAt.empty()) {
                domain.createdAt = Utils::getCurrentTimestamp();
            }
            domain.updatedAt = Utils::getCurrentTimestamp();

            // /api/domain/list only has basic fields; use /api/domain/detail to enrich.
            std::string detailCode = remote.domainCode.empty() ? domain.domainCode : remote.domainCode;
            if (!detailCode.empty()) {
                auto detailResult = api.detailDomainInfo(token, detailCode, 1);
                if (detailResult.ok) {
                    if (!detailResult.domainCode.empty()) {
                        domain.domainCode = detailResult.domainCode;
                    }
                    if (!detailResult.domainName.empty()) {
                        domain.name = detailResult.domainName;
                    }
                    if (!detailResult.domainPubKey.empty()) {
                        domain.publicKey = detailResult.domainPubKey;
                    }
                    if (detailResult.domainStatus == 1) {
                        domain.status = "运行中";
                    } else if (detailResult.domainStatus == 0) {
                        domain.status = "已关闭";
                    }
                    if (!detailResult.remarks.empty()) {
                        domain.description = detailResult.remarks;
                    }
                    if (!detailResult.userName.empty()) {
                        domain.creator = detailResult.userName;
                    } else if (creatorType == 1 && domain.creator.empty()) {
                        domain.creator = currentUser;
                    }
                    std::string payer = payerFromPayType(detailResult.payType);
                    if (!payer.empty()) {
                        domain.payer = payer;
                    }
                    if (!detailResult.createTime.empty()) {
                        domain.createdAt = detailResult.createTime;
                    }
                    if (!detailResult.visibleUsers.empty()) {
                        domain.visibleUsers = detailResult.visibleUsers;
                        for (auto& vu : domain.visibleUsers) {
                            vu.publicKey = domain.publicKey;
                            if (vu.account.empty()) {
                                vu.account = vu.authUserName;
                            }
                        }
                    }
                }
            } else if (creatorType == 1 && domain.creator.empty()) {
                domain.creator = currentUser;
            }

            if (!db.addDomain(domain)) {
                error = "更新本地安全域缓存失败: " + remote.domainPubKey;
                return false;
            }
        }
    }

    for (const auto& item : domainTypeByPubKey) {
        syncedDomains.push_back(item);
    }
    return true;
}

bool syncInstancesForCreatorDomains(Database& db,
                                    ApiClient::Client& api,
                                    const std::string& token,
                                    const std::set<std::string>& currentUserAliases,
                                    const std::vector<std::pair<std::string, int>>& syncedDomains,
                                    const std::string& filterDomainPubKey,
                                    std::set<std::string>* syncedInstanceKeys,
                                    std::string& error) {
    std::set<std::string> queriedDomainCodes;

    for (const auto& item : syncedDomains) {
        const std::string& domainPubKey = item.first;
        int creatorType = item.second;

        if (!filterDomainPubKey.empty() && domainPubKey != filterDomainPubKey) {
            continue;
        }

        auto domain = db.findDomainByIdentifier(domainPubKey);
        if (!domain || domain->domainCode.empty()) {
            continue;
        }
        if (!queriedDomainCodes.insert(domain->domainCode).second) {
            continue;
        }

        auto listResult = api.listDomainInstances(token, domain->domainCode, 1, -1);
        if (!listResult.ok) {
            error = "调用 /api/instance/list 失败(domainCode=" + domain->domainCode + ")";
            if (!listResult.error.empty()) {
                error += ": " + listResult.error;
            }
            return false;
        }

        for (const auto& remote : listResult.instances) {
            bool keep = true;
            if (creatorType == 2) {
                keep = false;
                if (!remote.userDisplayName.empty() &&
                           currentUserAliases.find(remote.userDisplayName) != currentUserAliases.end()) {
                    keep = true;
                } else if (!remote.authUserName.empty() &&
                           currentUserAliases.find(remote.authUserName) != currentUserAliases.end()) {
                    keep = true;
                }
            }
            if (!keep) {
                continue;
            }

            if (remote.instanceCode.empty()) {
                continue;
            }
            if (syncedInstanceKeys) {
                syncedInstanceKeys->insert(remote.instanceCode);
            }

            auto existing = db.getDomainInstance(remote.instanceCode);
            if (existing) {
                std::string remoteStatus = instanceStatusFromBackend(remote.instanceStatus);
                auto detailResult = api.detailDomainInstance(token, remote.instanceCode);
                if (detailResult.ok) {
                    remoteStatus = instanceStatusFromBackend(detailResult.instance.instanceStatus);
                } else if (isInstanceMissingOnBackend(detailResult)) {
                    deleteStaleLocalInstance(db, *existing);
                    continue;
                }

                std::string updateError;
                if (!updateExistingInstanceStatus(db, *existing, remoteStatus, updateError)) {
                    error = updateError;
                    return false;
                }
                continue;
            }

            DomainInstance merged;
            merged.id = 0;
            merged.instanceCode = remote.instanceCode;
            merged.domainPubKey = domainPubKey;
            if (!remote.instanceName.empty()) {
                merged.name = remote.instanceName;
            }
            merged.status = instanceStatusFromBackend(remote.instanceStatus);
            if (!remote.authUserName.empty()) {
                merged.creator = remote.authUserName;
            } else if (!remote.userDisplayName.empty()) {
                merged.creator = remote.userDisplayName;
            }
            if (!remote.createTime.empty()) {
                merged.createdAt = remote.createTime;
            } else if (merged.createdAt.empty()) {
                merged.createdAt = Utils::getCurrentTimestamp();
            }
            if (remote.volumnSize > 0) {
                merged.volumnSize = remote.volumnSize;
            }

            // Enrich each instance by /api/instance/detail before saving to local sqlite.
            if (!remote.instanceCode.empty()) {
                auto detailResult = api.detailDomainInstance(token, remote.instanceCode);
                if (detailResult.ok) {
                    if (!detailResult.instance.instanceCode.empty()) {
                        merged.instanceCode = detailResult.instance.instanceCode;
                    }
                    if (!detailResult.instance.instanceName.empty()) {
                        merged.name = detailResult.instance.instanceName;
                    }
                    merged.status = instanceStatusFromBackend(detailResult.instance.instanceStatus);
                    if (!detailResult.instance.authUserName.empty()) {
                        merged.creator = detailResult.instance.authUserName;
                    } else if (!detailResult.instance.userDisplayName.empty()) {
                        merged.creator = detailResult.instance.userDisplayName;
                    }
                    if (!detailResult.instance.createTime.empty()) {
                        merged.createdAt = detailResult.instance.createTime;
                    }
                    if (detailResult.instance.volumnSize > 0) {
                        merged.volumnSize = detailResult.instance.volumnSize;
                    }
                    if (detailResult.totalRunTime > 0) {
                        merged.duration = std::to_string(detailResult.totalRunTime);
                    }
                    if (!detailResult.extra.empty()) {
                        merged.extra = detailResult.extra;
                    }
                }
            }

            if (!db.saveDomainInstance(merged)) {
                error = "保存本地实例缓存失败: " + remote.instanceCode;
                return false;
            }
        }
    }

    return true;
}

bool refreshMissingLocalInstancesByDetail(Database& db,
                                          ApiClient::Client& api,
                                          const std::string& token,
                                          const std::vector<std::pair<std::string, int>>& syncedDomains,
                                          const std::string& filterDomainPubKey,
                                          const std::set<std::string>& syncedInstanceKeys) {
    std::set<std::string> accessibleDomainPubKeys;
    for (const auto& item : syncedDomains) {
        if (!item.first.empty()) {
            accessibleDomainPubKeys.insert(item.first);
        }
    }

    auto localInstances = db.getDomainInstances(filterDomainPubKey, "");
    for (const auto& local : localInstances) {
        if (local.instanceCode.empty()) {
            continue;
        }
        if (!filterDomainPubKey.empty() && local.domainPubKey != filterDomainPubKey) {
            continue;
        }
        if (!accessibleDomainPubKeys.empty() &&
            accessibleDomainPubKeys.find(local.domainPubKey) == accessibleDomainPubKeys.end()) {
            continue;
        }
        if (syncedInstanceKeys.find(local.instanceCode) != syncedInstanceKeys.end()) {
            continue;
        }

        auto detailResult = api.detailDomainInstance(token, local.instanceCode);
        if (!detailResult.ok) {
            if (isInstanceMissingOnBackend(detailResult)) {
                deleteStaleLocalInstance(db, local);
            }
            continue;
        }

        std::string updateError;
        updateExistingInstanceStatus(db, local,
                                     instanceStatusFromBackend(detailResult.instance.instanceStatus),
                                     updateError);
    }

    return true;
}
} // namespace

namespace InstanceCommands {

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
    
    if (action == "create") {
        return create(options);
    } else if (action == "list") {
        return list(options);
    } else if (action == "show") {
        return show(options);
    } else if (action == "start") {
        return start(options);
    } else if (action == "delete") {
        return deleteInstance(options);
    } else if (action == "add-whitelist") {
        return addWhitelist(options);
    } else if (action == "remove-whitelist") {
        return removeWhitelist(options);
    } else if (action == "import") {
        return importFile(options);
    } else if (action == "export") {
        return exportFile(options);
    } else if (action == "submit") {
        return submit(options);
    } else {
        Output::printError("未知操作: " + action);
        printHelp();
        return 2;
    }
}

int create(const CommandOptions& options) {
    std::string domainId = options.getOption("d", options.getOption("domain"));
    std::string name = options.getOption("n", options.getOption("name"));
    std::string durationStr = options.getOption("duration");
    std::string disk = options.getOption("disk");
    std::string whitelist = options.getOption("whitelist", "");
    
    if (domainId.empty()) {
        Output::printError("请提供所属安全域 (-d 或 --domain)");
        return 2;
    }
    if (name.empty()) {
        Output::printError("请提供实例名称 (-n 或 --name)");
        return 2;
    }
    if (durationStr.empty()) {
        Output::printError("请提供实例时长 (--duration)，单位为月");
        return 2;
    }
    if (disk.empty()) {
        Output::printError("请提供磁盘分区路径 (--disk)");
        return 2;
    }
    
    int duration = std::stoi(durationStr);
    if (duration <= 0) {
        Output::printError("实例时长必须大于0");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto domain = db.findDomainByIdentifier(domainId);
    if (!domain) {
        Output::printError("未找到安全域: " + domainId);
        return 5;
    }
    
    auto domainDetail = db.getDomain(domain->publicKey);
    if (!domainDetail) {
        Output::printError("无法获取安全域详情");
        return 5;
    }
    
    if (domainDetail->status != "运行中") {
        Output::printError("安全域 \"" + domainDetail->name + "\" 不在运行状态，无法创建实例");
        return 7;
    }
    
    std::string currentUser = AuthCommands::getCurrentUser();
    std::string createdAt = Utils::getCurrentTimestamp();
    std::string volumnId;
    long long volumnSizeBytes = 0;
    if (!Utils::getVolumeInfo(disk, volumnId, volumnSizeBytes)) {
        Output::printError("无法获取磁盘分区信息: " + disk);
        return 2;
    }
    bool volumeCheckOk = false;
    if (db.isVolumeIdUsed(volumnId, &volumeCheckOk)) {
        std::string occupiedInstanceId = db.getInstanceIdByVolumeId(volumnId);
        std::string occupiedMount = db.getDiskPartitionByVolumeId(volumnId);
        if (occupiedInstanceId.empty()) {
            occupiedInstanceId = "未知";
        }
        if (occupiedMount.empty()) {
            occupiedMount = disk;
        }
        Output::printError("设备已被安全域实例 \"" + occupiedInstanceId + "\" 占用，无法创建安全域实例。设备UUID: \"" + volumnId + "\"，挂载点: \"" + occupiedMount + "\"");
        return 2;
    }
    if (!volumeCheckOk) {
        Output::printError("无法校验设备是否被占用，请稍后重试。");
        return 1;
    }
    
    // Create instance detail
    DomainInstance instance;
    instance.domainPubKey = domain->publicKey;
    instance.status = "待审核";
    instance.name = name;
    instance.creator = currentUser;
    instance.diskPartition = disk;
    instance.createdAt = createdAt;
    instance.duration = durationStr;
    instance.volumnId = volumnId;
    instance.volumnSize = volumnSizeBytes;
    
    std::vector<ApiClient::Client::ApplyFile> applyFiles;
    if (!whitelist.empty()) {
        auto filePaths = Utils::split(whitelist, ',');
        for (const auto& rawPath : filePaths) {
            std::string path = Utils::normalizePath(rawPath);
            if (!Utils::fileExists(path)) {
                Output::printError("文件不存在: " + path);
                return 2;
            }
            long long size = Utils::getFileSize(path);
            if (size < 0) {
                Output::printError("无法获取文件大小: " + path);
                return 2;
            }
            std::string hash = Utils::sha256File(path);
            if (hash.empty()) {
                Output::printError("计算文件hash失败: " + path);
                return 2;
            }

            ApiClient::Client::ApplyFile f;
            f.fileName = Utils::getFileName(path);
            f.filePath = path;
            f.fileHash = hash;
            f.fileSize = size;
            applyFiles.push_back(f);
        }
    }

    instance.acl = buildAclJson(applyFiles);
    updateWhitelistFromAcl(instance, applyFiles);
    
    if (!db.saveDomainInstance(instance)) {
        Output::printError("创建安全域实例失败");
        return 1;
    }

    std::string token;
    auto currentUserInfo = db.getUserByUsername(currentUser);
    if (currentUserInfo) {
        token = currentUserInfo->token;
    }
    std::string domainCode = domainDetail->domainCode.empty() ? domain->domainCode : domainDetail->domainCode;
    if (domainCode.empty()) {
        domainCode = domain->publicKey;
    }

    // Direct API call to /api/instance/create
    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/instance/create");
            return 1;
        }
        auto createResult = api.createDomainInstance(instance, applyFiles, token, domainCode);
        if (!createResult.ok) {
            Output::printError("调用后端接口失败: 创建安全域实例");
            return 1;
        }
        if (!createResult.instanceCode.empty()) {
            instance.instanceCode = createResult.instanceCode;
        }
        if (!createResult.fileList.empty() && !applyFiles.empty()) {
            size_t count = std::min(applyFiles.size(), createResult.fileList.size());
            for (size_t i = 0; i < count; ++i) {
                applyFiles[i].fileCode = createResult.fileList[i].fileCode;
            }
            instance.acl = buildAclJson(applyFiles);
            updateWhitelistFromAcl(instance, applyFiles);
        }
        db.saveDomainInstance(instance);
    }

    // Enqueue mutation to outbox
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    std::stringstream instPayload;
    instPayload << "{\"id\":\"" << JsonHelper::escapeJsonString(std::to_string(instance.id))
                << "\",\"instanceCode\":\"" << JsonHelper::escapeJsonString(instance.instanceCode)
                << "\",\"pubKey\":\"" << JsonHelper::escapeJsonString(instance.domainPubKey)
                << "\",\"status\":\"" << JsonHelper::escapeJsonString(instance.status)
                << "\",\"name\":\"" << JsonHelper::escapeJsonString(instance.name)
                << "\",\"creator\":\"" << JsonHelper::escapeJsonString(instance.creator)
                << "\",\"diskPartition\":\"" << JsonHelper::escapeJsonString(instance.diskPartition)
                << "\",\"createdAt\":\"" << JsonHelper::escapeJsonString(instance.createdAt)
                << "\",\"duration\":\"" << JsonHelper::escapeJsonString(instance.duration) << "\"}";
    syncMgr.enqueueMutation("domain_instance", std::to_string(instance.id), "upsert", instPayload.str());
    
    std::cout << std::endl;
    Output::printSuccess("安全域实例创建成功！实例需等待安全域创建者审核。");
    
    std::string displayInstanceCode = instance.instanceCode.empty()
            ? std::to_string(instance.id)
            : instance.instanceCode;
    std::vector<std::pair<std::string, std::string>> items = {
        {"实例编码", displayInstanceCode},
        {"实例名称", name},
        {"所属安全域", domainDetail->name},
        {"状态", "待审核"},
        {"创建者", currentUser},
        {"申请时长", durationStr + "个月"},
        {"磁盘分区", disk},
        {"申请时间", createdAt}
    };
    Output::printDetailBox("实例详情", items);
    
    if (!applyFiles.empty()) {
        std::cout << std::endl << "申请文件列表:" << std::endl;
        for (size_t i = 0; i < applyFiles.size(); ++i) {
            std::cout << "  " << (i + 1) << ". " << applyFiles[i].fileName
                      << " (" << applyFiles[i].filePath << ")" << std::endl;
        }
    }
    
    return 0;
}

int list(const CommandOptions& options) {
    std::string domainId = options.getOption("d", options.getOption("domain", ""));
    std::string statusFilter = options.getOption("status", "");
    std::string format = options.format;
    
    // Convert status filter
    if (statusFilter == "pending") statusFilter = "待审核";
    else if (statusFilter == "authorized") statusFilter = "已授权";
    else if (statusFilter == "running") statusFilter = "运行中";
    else if (statusFilter == "expired") statusFilter = "已结束";
    else if (statusFilter == "closed") statusFilter = "已关闭";
    else if (statusFilter == "rejected") statusFilter = "已拒绝";
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }

    std::string currentUser = AuthCommands::getCurrentUser();
    auto currentUserInfo = db.getUserByUsername(currentUser);
    std::set<std::string> currentUserAliases;
    if (!currentUser.empty()) {
        currentUserAliases.insert(currentUser);
    }
    if (currentUserInfo) {
        if (!currentUserInfo->username.empty()) {
            currentUserAliases.insert(currentUserInfo->username);
        }
        if (!currentUserInfo->authUserName.empty()) {
            currentUserAliases.insert(currentUserInfo->authUserName);
        }
    }

    auto& api = ApiClient::Client::instance();
    std::string token;
    std::vector<std::pair<std::string, int>> syncedDomains;
    if (api.enabled()) {
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/domain/list 和 /api/instance/list");
            return 1;
        }

        std::string syncErr;
        if (!syncCreatorDomainsForInstanceList(db, api, currentUser, token, syncedDomains, syncErr)) {
            Output::printError(syncErr);
            return 1;
        }
    }

    std::string domainPubKey;
    if (!domainId.empty()) {
        auto domain = db.findDomainByIdentifier(domainId);
        if (!domain) {
            Output::printError("未找到安全域: " + domainId);
            return 5;
        }
        domainPubKey = domain->publicKey;
    }

    std::set<std::string> syncedInstanceKeys;
    if (api.enabled()) {
        std::string syncErr;
        if (!syncInstancesForCreatorDomains(db, api, token, currentUserAliases,
                                            syncedDomains, domainPubKey, &syncedInstanceKeys, syncErr)) {
            Output::printError(syncErr);
            return 1;
        }

        refreshMissingLocalInstancesByDetail(db, api, token, syncedDomains, domainPubKey, syncedInstanceKeys);
    }

    auto instances = db.getDomainInstances(domainPubKey, statusFilter);
    
    // Filter by current user:
    // 1) instances created by current user
    // 2) instances under domains created by current user
    std::vector<DomainInstance> filteredInstances;
    std::set<std::string> seenInstanceNames;
    for (const auto& inst : instances) {
        bool isOwnInstance = currentUserAliases.find(inst.creator) != currentUserAliases.end();

        bool inOwnDomain = false;
        auto domain = db.findDomainByIdentifier(inst.domainPubKey);
        if (domain && currentUserAliases.find(domain->creator) != currentUserAliases.end()) {
            inOwnDomain = true;
        }

        if (!isOwnInstance && !inOwnDomain) {
            continue;
        }

        std::string dedupKey = inst.name.empty() ? (inst.instanceCode.empty() ? std::to_string(inst.id) : inst.instanceCode) : inst.name;
        if (!dedupKey.empty() && !seenInstanceNames.insert(dedupKey).second) {
            continue;
        }
        filteredInstances.push_back(inst);
    }
    
    std::cout << std::endl;
    std::cout << "安全域实例列表 (共 " << filteredInstances.size() << " 个)" << std::endl;
    
    if (filteredInstances.empty()) {
        Output::printInfo("暂无安全域实例。");
        return 0;
    }
    
    TablePrinter table;
    table.setHeaders({"#", "安全域实例编码", "实例名称", "所属安全域", "状态", "创建时间"});

    int index = 1;
    for (const auto& inst : filteredInstances) {
        auto domain = db.findDomainByIdentifier(inst.domainPubKey);
        std::string domainName = domain ? domain->name : inst.domainPubKey;
        
        table.addRow({
            std::to_string(index++),
            inst.instanceCode,
            inst.name,
            domainName,
            inst.status,
            inst.createdAt
        });
    }
    
    if (format == "json") {
        table.printJson();
    } else {
        table.print();
    }
    
    return 0;
}

int show(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    std::string section = options.getOption("section", "all");
    
    if (identifier.empty()) {
        Output::printError("请提供实例名称或编码");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto instance = db.getDomainInstance(identifier);
    if (!instance) {
        Output::printError("未找到安全域实例: " + identifier);
        return 5;
    }

    auto& api = ApiClient::Client::instance();
    std::string token;

    {
        if (!api.enabled()) {
            Output::printError("后端接口未启用，无法调用 /api/instance/detail");
            return 1;
        }

        auto currentUserInfo = db.getUserByUsername(AuthCommands::getCurrentUser());
        token = currentUserInfo ? currentUserInfo->token : "";
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/instance/detail");
            return 1;
        }

        std::string instanceCode = instance->instanceCode.empty() ? std::to_string(instance->id) : instance->instanceCode;
        auto detailResult = api.detailDomainInstance(token, instanceCode);
        if (!detailResult.ok) {
            Output::printError("调用后端接口失败: 获取实例详情");
            return 1;
        }

        std::string refreshedStatus = instanceStatusFromBackend(detailResult.instance.instanceStatus);
        if (!refreshedStatus.empty() && refreshedStatus != instance->status) {
            if (!db.updateInstanceStatus(std::to_string(instance->id), refreshedStatus)) {
                Output::printError("更新本地实例状态失败");
                return 1;
            }
            instance->status = refreshedStatus;
        }
    }
    
    auto domain = db.findDomainByIdentifier(instance->domainPubKey);
    std::string domainName = domain ? domain->name : instance->domainPubKey;
    
    std::cout << std::endl;
    std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;
    std::cout << "                      安全域实例详情" << std::endl;
    std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;
    
    if (section == "all" || section == "info") {
        Output::printSectionHeader("基本信息");
        
        std::string expiryDate = Utils::calculateExpiryDate(instance->createdAt, 
                                                            std::stoi(instance->duration.empty() ? "0" : instance->duration));
        
        std::vector<std::pair<std::string, std::string>> items = {
            {"实例编码", instance->instanceCode.empty() ? std::to_string(instance->id) : instance->instanceCode},
            {"实例名称", instance->name},
            {"所属安全域", domainName},
            {"状态", instance->status},
            {"创建者", instance->creator},
            {"路径", instance->diskPartition},
            {"创建时间", instance->createdAt},
            {"到期时间", expiryDate.empty() ? "-" : expiryDate}
        };
        Output::printDetailBox("基本信息", items);
    }
    
    if (section == "all" || section == "whitelist") {
        std::string instanceCode = instance->instanceCode.empty()
                                   ? std::to_string(instance->id)
                                   : instance->instanceCode;
        auto whitelistAudits = db.getExporAudits(instanceCode, 1);

        for (auto& audit : whitelistAudits) {
            refreshApplyAuditFromBackend(db, api, token, audit, "白名单申请");
        }

        struct WhitelistRow {
            std::string applyCode;
            std::string fileName;
            std::string filePath;
            std::string status;
            std::string applyTime;
        };
        std::vector<WhitelistRow> whitelistRows;
        for (const auto& audit : whitelistAudits) {
            std::string applyCode = audit.applyCode.empty()
                                    ? std::to_string(audit.id)
                                    : audit.applyCode;
            std::string applyTime = audit.applyTime.empty() ? "-" : audit.applyTime;
            if (audit.fileItems.empty()) {
                whitelistRows.push_back({
                    applyCode,
                    "-",
                    "-",
                    audit.status,
                    applyTime
                });
                continue;
            }
            const auto& mainItem = audit.fileItems.front();
            std::string filePath = mainItem.filePath.empty() ? "-" : mainItem.filePath;
            std::string fileName = mainItem.fileName.empty()
                                   ? (mainItem.filePath.empty() ? "-" : Utils::getFileName(mainItem.filePath))
                                   : mainItem.fileName;
            whitelistRows.push_back({
                applyCode,
                fileName,
                filePath,
                audit.status,
                applyTime
            });
        }

        Output::printSectionHeader("应用白名单");
        std::cout << "(共 " << whitelistRows.size() << " 个)" << std::endl;
        
        if (whitelistRows.empty()) {
            Output::printInfo("暂无应用白名单。");
        } else {
            TablePrinter table;
            table.setHeaders({"#", "申请编号", "应用名称", "路径", "状态", "申请时间"});
            for (size_t i = 0; i < whitelistRows.size(); ++i) {
                table.addRow({
                    std::to_string(i + 1),
                    whitelistRows[i].applyCode,
                    whitelistRows[i].fileName,
                    whitelistRows[i].filePath,
                    whitelistRows[i].status,
                    whitelistRows[i].applyTime
                });
            }
            table.print();
        }
    }
    
    if (section == "all" || section == "exports") {
        auto exports = db.getExporAudits(instance->instanceCode.empty()
                                         ? std::to_string(instance->id)
                                         : instance->instanceCode,
                                         2);

        for (auto& exp : exports) {
            refreshApplyAuditFromBackend(db, api, token, exp, "导出申请");
        }
        
        Output::printSectionHeader("文件导出申请");
        std::cout << "(共 " << exports.size() << " 个)" << std::endl;
        
        if (exports.empty()) {
            Output::printInfo("暂无文件导出申请。");
        } else {
            TablePrinter table;
            table.setHeaders({"#", "申请编号", "文件数量", "文件大小", "状态", "申请时间"});
            for (size_t i = 0; i < exports.size(); ++i) {
                table.addRow({
                    std::to_string(i + 1),
                    exports[i].applyCode.empty() ? std::to_string(exports[i].id) : exports[i].applyCode,
                    std::to_string(exports[i].fileCount),
                    Output::formatFileSize(exports[i].totalFileSize),
                    exports[i].status,
                    exports[i].applyTime
                });
            }
            table.print();
        }
    }
    
    return 0;
}

int start(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    std::string forwardedSkey = options.getOption("domain-key");
    bool force = options.force;
    
    if (identifier.empty()) {
        Output::printError("请提供实例名称或编码");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto instance = db.getDomainInstance(identifier);
    if (!instance) {
        Output::printError("未找到安全域实例: " + identifier);
        return 5;
    }
    
    std::string currentUser = AuthCommands::getCurrentUser();
    if (instance->creator != currentUser) {
        Output::printError("只有实例创建者才能启动实例");
        return 4;
    }

    auto domainDetail = db.getDomain(instance->domainPubKey);
    if (!domainDetail) {
        Output::printError("无法获取安全域详情");
        return 5;
    }

    if (instance->status != "已授权") {
        if (instance->status == "待审核") {
            Output::printError("实例尚未审核通过，请等待安全域创建者审核");
        } else if (instance->status == "运行中") {
            Output::printInfo("实例已经在运行中。");
            return 0;
        } else {
            Output::printError("实例当前状态为 \"" + instance->status + "\"，无法启动");
        }
        return 7;
    }
    
    // Show cost confirmation
    int duration = std::stoi(instance->duration.empty() ? "0" : instance->duration);
    long long storageGB = 50; // Mock storage
    long long costPerGBMonth = 30;
    long long totalCost = storageGB * duration * costPerGBMonth;
    
    std::cout << std::endl;
    std::cout << "正在启动安全域实例..." << std::endl;
    
    std::vector<std::pair<std::string, std::string>> costItems = {
        {"实例名称", instance->name},
        {"存储空间", std::to_string(storageGB) + " GB"},
        {"实例时长", std::to_string(duration) + "个月"},
        {"计费规则", std::to_string(costPerGBMonth) + "元/GB/月"},
        {"预计费用", std::to_string(totalCost) + ".00 元"}
    };
    Output::printDetailBox("实例化费用确认", costItems);
    
    if (!force) {
        if (!Output::confirm("确认启动并支付？", false)) {
            Output::printInfo("操作已取消。");
            return 0;
        }
    }

    auto& api = ApiClient::Client::instance();
    std::string token;
    if (api.enabled()) {
        auto currentUserInfo = db.getUserByUsername(currentUser);
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }
    }
    std::string instanceCode = instance->instanceCode.empty() ? std::to_string(instance->id) : instance->instanceCode;
    ycrypto::bytes decryptedForwardedSkey;
    if (!forwardedSkey.empty()) {
        if (!api.enabled()) {
            Output::printError("后端接口未启用，无法解密 domain-key");
            return 1;
        }
        if (token.empty()) {
            Output::printError("未获取到token，无法解密 domain-key");
            return 1;
        }
        if (domainDetail->domainCode.empty()) {
            Output::printError("解密 domain-key 失败: 安全域缺少domainCode");
            return 1;
        }
        if (domainDetail->creator.empty()) {
            Output::printError("解密 domain-key 失败: 安全域创建者为空");
            return 1;
        }

        std::string authUserId;
        std::string resolveError;
        if (!resolveDomainCreatorAuthUserId(api, token, *domainDetail, authUserId, resolveError)) {
            Output::printError("查询安全域创建者失败: " + resolveError);
            return 1;
        }

        std::string decryptedForwardedSkeyText;
        std::string decryptError;
        if (!EncryptUtils::decryptTextForAuthUserId(forwardedSkey, authUserId,
                                                    decryptedForwardedSkeyText, decryptError)) {
            Output::printError("解密 domain-key 失败: " + decryptError);
            return 1;
        }
    }
    (void)decryptedForwardedSkey;

    auto trammelAddResult = trammelAddDomain(instance->diskPartition);
    if (!trammelAddResult.ok) {
        Output::printError("启动实例失败：内核注册安全域失败。原因: " + trammelAddResult.error);
        return 1;
    }
    int trammelDomainId = trammelAddResult.domainId;

    // Direct API call to /api/instance/run
    if (api.enabled()) {
        if (token.empty()) {
            trammelRemoveDomain(trammelDomainId);
            Output::printError("未获取到token，无法调用 /api/instance/run");
            return 1;
        }
        if (!api.runDomainInstance(token, instanceCode)) {
            trammelRemoveDomain(trammelDomainId);
            Output::printError("调用后端接口失败: 启动实例");
            return 1;
        }
    }
    
    // Update status and persist kernel domain_id
    instance->status = "运行中";
    if (trammelDomainId > 0) {
        instance->extra = withTrammelDomainId(instance->extra, trammelDomainId);
    }
    if (!forwardedSkey.empty()) {
        instance->extra = withForwardedSkey(instance->extra, forwardedSkey);
    }
    if (!db.saveDomainInstance(*instance)) {
        trammelRemoveDomain(trammelDomainId);
        Output::printError("启动实例失败");
        return 1;
    }

    // Enqueue mutation to outbox
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    std::stringstream instPayload;
    instPayload << "{\"id\":\"" << JsonHelper::escapeJsonString(std::to_string(instance->id))
                << "\",\"status\":\"运行中\"}";
    syncMgr.enqueueMutation("domain_instance", std::to_string(instance->id), "upsert", instPayload.str());

#if ENABLE_SYNC_API
    syncMgr.startSync();
#endif
    
    std::string expiryDate = Utils::calculateExpiryDate(Utils::getCurrentTimestamp(), duration);
    
    std::cout << std::endl;
    Output::printSuccess("安全域实例 \"" + instance->name + "\" 已启动！");
    std::cout << "状态: 运行中" << std::endl;
    std::cout << "到期时间: " << expiryDate << std::endl;
    
    return 0;
}

int deleteInstance(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    bool force = options.force;
    
    if (identifier.empty()) {
        Output::printError("请提供实例名称或编码");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto instance = db.getDomainInstance(identifier);
    if (!instance) {
        Output::printError("未找到安全域实例: " + identifier);
        return 5;
    }
    
    std::string currentUser = AuthCommands::getCurrentUser();
    if (instance->creator != currentUser) {
        Output::printError("只有实例创建者才能删除实例");
        return 4;
    }
    
    if (!force) {
        std::cout << std::endl;
        Output::printWarning("删除安全域实例后，实例内的所有数据将无法恢复。");
        if (!Output::confirm("确认删除实例 \"" + instance->name + "\"？", false)) {
            Output::printInfo("操作已取消。");
            return 0;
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
        std::string instanceCode = instance->instanceCode.empty() ? std::to_string(instance->id) : instance->instanceCode;
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/instance/delete");
            return 1;
        }
        if (!api.deleteDomainInstance(token, instanceCode)) {
            Output::printError("调用后端接口失败: 删除实例");
            return 1;
        }
    }

    int trammelDomainId = parseTrammelDomainId(instance->extra);
    if (trammelDomainId > 0) {
        auto trammelRemoveResult = trammelRemoveDomain(trammelDomainId);
        if (!trammelRemoveResult.ok) {
            Output::printError("删除实例失败：内核移除安全域失败。原因: " + trammelRemoveResult.error);
            return 1;
        }
    }
#if defined(PLATFORM_LINUX)
    else if (instance->status == "运行中") {
        Output::printError("删除实例失败：实例处于运行中，但未找到内核domain_id。");
        return 1;
    }
#endif

    if (!db.deleteInstance(std::to_string(instance->id))) {
        Output::printError("删除实例失败");
        return 1;
    }

    // Enqueue delete mutation to outbox
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    std::stringstream instPayload;
    instPayload << "{\"id\":\"" << JsonHelper::escapeJsonString(std::to_string(instance->id)) << "\"}";
    syncMgr.enqueueMutation("domain_instance", std::to_string(instance->id), "delete", instPayload.str());

#if ENABLE_SYNC_API
    syncMgr.startSync();
#endif
    
    std::cout << std::endl;
    Output::printSuccess("安全域实例 \"" + instance->name + "\" 已删除。");
    
    return 0;
}

int addWhitelist(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    std::string appPath = options.getOption("p", options.getOption("path"));
    std::string reason = options.getOption("reason", "");
    
    if (identifier.empty()) {
        Output::printError("请提供实例名称或编码");
        return 2;
    }
    if (appPath.empty()) {
        Output::printError("请提供应用程序路径 (-p 或 --path)");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto instance = db.getDomainInstance(identifier);
    if (!instance) {
        Output::printError("未找到安全域实例: " + identifier);
        return 5;
    }
    
    std::string currentUser = AuthCommands::getCurrentUser();
    if (instance->creator != currentUser) {
        Output::printError("只有实例创建者才能修改白名单");
        return 4;
    }
    if (instance->status != "运行中") {
        Output::printError("实例 \"" + instance->name + "\" 不在运行状态，无法添加白名单");
        return 7;
    }
    
    std::string normalizedPath = Utils::normalizePath(appPath);
    if (!Utils::fileExists(normalizedPath)) {
        Output::printError("文件不存在: " + normalizedPath);
        return 2;
    }

    ApiClient::Client::ApplyFile aclFile;
    std::string applyFileError;
    if (!buildApplyFileFromPath(normalizedPath, aclFile, applyFileError)) {
        Output::printError(applyFileError);
        return 2;
    }
    
    auto existingFiles = parseAclFiles(instance->acl);
    for (const auto& f : existingFiles) {
        if (f.filePath == normalizedPath) {
            Output::printError("应用 \"" + Utils::getFileName(appPath) + "\" 已在白名单中");
            return 6;
        }
    }
    
    existingFiles.push_back(aclFile);
    size_t newAclFileIndex = existingFiles.size() - 1;
    instance->acl = buildAclJson(existingFiles);
    updateWhitelistFromAcl(*instance, existingFiles);

    std::string token;
    auto currentUserInfo = db.getUserByUsername(currentUser);
    if (currentUserInfo) {
        token = currentUserInfo->token;
    }
    std::string applyReason = reason.empty() ? "申请白名单" : reason;
    std::string instanceCode = instance->instanceCode.empty() ? std::to_string(instance->id) : instance->instanceCode;

    // Direct API call
    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/instanceApply/create");
            return 1;
        }

        auto applyFilesResult = buildWhitelistApplyFiles(normalizedPath, aclFile);
        if (!applyFilesResult.ok) {
            Output::printError("构建白名单申请文件列表失败: " + applyFilesResult.error);
            return 1;
        }
        if (!applyFilesResult.skippedVirtualDeps.empty()) {
            Output::printWarning("已跳过无真实路径的动态依赖项: " +
                                 Utils::join(applyFilesResult.skippedVirtualDeps, ", "));
        }

        auto applyFiles = applyFilesResult.files;
        auto applyResult = api.createInstanceApply(1, applyReason, instanceCode, applyFiles, token);
        if (!applyResult.ok) {
            Output::printError("调用后端接口失败: 添加白名单申请");
            return 1;
        }
        if (applyResult.applyCode.empty()) {
            Output::printError("后端未返回applyCode，无法写入申请记录");
            return 1;
        }
        if (applyResult.fileList.size() != applyFiles.size()) {
            Output::printError("后端返回的fileList数量与申请文件数量不一致");
            return 1;
        }

        for (size_t i = 0; i < applyFiles.size(); ++i) {
            applyFiles[i].fileCode = applyResult.fileList[i].fileCode;
        }
        existingFiles[newAclFileIndex].fileCode = applyFiles.front().fileCode;
        instance->acl = buildAclJson(existingFiles);
        updateWhitelistFromAcl(*instance, existingFiles);

        ExporAudit audit;
        audit.applyCode = applyResult.applyCode;
        audit.applyType = 1;
        audit.instanceCode = instanceCode;
        audit.publicKey = instance->domainPubKey;
        audit.applicant = currentUser;
        audit.fileCount = static_cast<int>(applyFiles.size());
        audit.totalFileSize = 0;
        audit.status = "待审核";
        audit.applyTime = Utils::getCurrentTimestamp();
        audit.reason = applyReason;
        audit.fileItems.reserve(applyFiles.size());
        for (const auto& applyFile : applyFiles) {
            ExportFileItem fileItem;
            fileItem.fileCode = applyFile.fileCode;
            fileItem.fileName = applyFile.fileName;
            fileItem.filePath = applyFile.filePath;
            fileItem.fileHash = applyFile.fileHash;
            fileItem.fileSize = applyFile.fileSize;
            audit.totalFileSize += applyFile.fileSize;
            audit.fileItems.push_back(fileItem);
        }
        if (!db.createExporAudit(audit)) {
            Output::printError("写入申请记录失败");
            return 1;
        }
    }

    if (!db.updateDomainInstanceAuthFileAndAcl(std::to_string(instance->id), instance->authFile, instance->acl)) {
        Output::printError("保存白名单失败");
        return 1;
    }

    std::cout << std::endl;
    Output::printSuccess("已将应用 \"" + Utils::getFileName(appPath) + "\" 添加到实例 \"" + instance->name + "\" 的白名单。");
    
    std::cout << std::endl << "当前应用白名单:" << std::endl;
    for (size_t i = 0; i < existingFiles.size(); ++i) {
        std::cout << "  " << (i + 1) << ". " << Utils::getFileName(existingFiles[i].filePath)
                  << " (" << existingFiles[i].filePath << ")" << std::endl;
    }
    
    return 0;
}

int removeWhitelist(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    std::string appPath = options.getOption("p", options.getOption("path"));
    
    if (identifier.empty()) {
        Output::printError("请提供实例名称或编码");
        return 2;
    }
    if (appPath.empty()) {
        Output::printError("请提供应用程序路径或名称 (-p 或 --path)");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto instance = db.getDomainInstance(identifier);
    if (!instance) {
        Output::printError("未找到安全域实例: " + identifier);
        return 5;
    }
    
    std::string currentUser = AuthCommands::getCurrentUser();
    if (instance->creator != currentUser) {
        Output::printError("只有实例创建者才能修改白名单");
        return 4;
    }
    if (instance->status != "运行中") {
        Output::printError("实例 \"" + instance->name + "\" 不在运行状态，无法移除白名单");
        return 7;
    }
    
    auto existingFiles = parseAclFiles(instance->acl);
    bool removed = false;
    std::string removedName;
    std::vector<ApiClient::Client::ApplyFile> remaining;
    remaining.reserve(existingFiles.size());
    for (const auto& f : existingFiles) {
        if (!removed && (f.filePath == appPath || Utils::getFileName(f.filePath) == appPath)) {
            removed = true;
            removedName = Utils::getFileName(f.filePath);
            continue;
        }
        remaining.push_back(f);
    }
    if (!removed) {
        Output::printError("应用 \"" + appPath + "\" 不在白名单中");
        return 5;
    }
    instance->acl = buildAclJson(remaining);
    updateWhitelistFromAcl(*instance, remaining);
    if (!db.updateDomainInstanceAuthFileAndAcl(std::to_string(instance->id), instance->authFile, instance->acl)) {
        Output::printError("移除白名单失败");
        return 1;
    }

    std::cout << std::endl;
    Output::printSuccess("已将应用 \"" + removedName + "\" 从实例 \"" + instance->name + "\" 的白名单中移除。");
    
    std::cout << std::endl << "当前应用白名单:" << std::endl;
    if (remaining.empty()) {
        std::cout << "  (无)" << std::endl;
    } else {
        for (size_t i = 0; i < remaining.size(); ++i) {
            std::cout << "  " << (i + 1) << ". " << Utils::getFileName(remaining[i].filePath)
                      << " (" << remaining[i].filePath << ")" << std::endl;
        }
    }
    
    return 0;
}

int importFile(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    std::string filePath = options.getOption("f", options.getOption("file"));
    
    if (identifier.empty()) {
        Output::printError("请提供实例名称或编码");
        return 2;
    }
    if (filePath.empty()) {
        Output::printError("请提供要导入的文件路径 (-f 或 --file)");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto instance = db.getDomainInstance(identifier);
    if (!instance) {
        Output::printError("未找到安全域实例: " + identifier);
        return 5;
    }
    
    if (instance->status != "运行中") {
        Output::printError("实例 \"" + instance->name + "\" 不在运行状态，无法导入文件");
        return 7;
    }
    
    if (!Utils::fileExists(filePath)) {
        Output::printError("文件不存在: " + filePath);
        return 9;
    }
    
    // Get domain detail to retrieve private key for decryption
    auto domainDetail = db.getDomain(instance->domainPubKey);
    if (!domainDetail) {
        Output::printError("无法获取安全域详情");
        return 5;
    }

    auto& api = ApiClient::Client::instance();
    std::string token;
    if (api.enabled()) {
        auto currentUserInfo = db.getUserByUsername(AuthCommands::getCurrentUser());
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }
    }
    
    std::string fileName = Utils::getFileName(filePath);
    std::string destDir = instance->diskPartition;
    if (!destDir.empty() && destDir.back() != '/' && destDir.back() != '\\') {
        destDir += "/";
    }
    
    // Check if it's a sealed file (encrypted)
    bool isSealedFile = fileName.length() > 7 && 
                        fileName.substr(fileName.length() - 7) == ".sealed";
    
    // Determine destination file name
    std::string destFileName = fileName;
    if (isSealedFile) {
        destFileName = fileName.substr(0, fileName.length() - 7);
    }
    std::string destPath = destDir + destFileName;
    destPath = EncryptUtils::ensureUniquePath(destPath);
    
    std::cout << std::endl;
    
    int result = 0;
    if (isSealedFile) {
        std::string privateKeyHex = domainDetail->privateKey;
        if (!instance->extra.empty()) {
            auto extraObj = JsonHelper::parseJsonObject(instance->extra);
            auto forwardedIt = extraObj.find(kForwardedSkeyKey);
            if (forwardedIt != extraObj.end() && !forwardedIt->second.empty()) {
                if (!api.enabled()) {
                    Output::printError("后端接口未启用，无法解析 forwarded_skey");
                    return 1;
                }
                if (token.empty()) {
                    Output::printError("未获取到token，无法解析 forwarded_skey");
                    return 1;
                }

                std::string authUserId;
                std::string resolveError;
                if (!resolveDomainCreatorAuthUserId(api, token, *domainDetail, authUserId, resolveError)) {
                    Output::printError("查询安全域创建者失败: " + resolveError);
                    return 1;
                }

                std::string decryptedPrivateKey;
                std::string decryptError;
                if (!EncryptUtils::decryptTextForAuthUserId(forwardedIt->second, authUserId,
                                                            decryptedPrivateKey, decryptError)) {
                    Output::printError("解析 forwarded_skey 失败: " + decryptError);
                    return 1;
                }

                ycrypto::bytes decryptedPrivateKeyBytes(decryptedPrivateKey.data(),
                                                        decryptedPrivateKey.size());
                auto decryptedPrivateKeyHex = decryptedPrivateKeyBytes.as<ycrypto::hex_bytes>();
                privateKeyHex.assign(reinterpret_cast<const char*>(decryptedPrivateKeyHex.data()),
                                     decryptedPrivateKeyHex.size());
            }
        }

        if (privateKeyHex.empty()) {
            Output::printError("未找到安全域私钥，无法解密文件");
            return 5;
        }
            
        std::cout << "正在解密并导入文件..." << std::endl;
        result = EncryptUtils::decryptFile(filePath, destPath, privateKeyHex);
            
        if (result != 0) {
            Output::printError("文件解密失败，错误码: " + std::to_string(result));
            return 1;
        }
            
        std::cout << "████████████████████████████████████████ 100%" << std::endl;
        std::cout << std::endl;
        Output::printSuccess("解密导入成功！");
    } else {
        // Unencrypted file - just copy
        std::cout << "正在导入文件..." << std::endl;
        result = EncryptUtils::copyFile(filePath, destPath);
        
        if (result != 0) {
            Output::printError("文件复制失败");
            return 1;
        }
        
        std::cout << "████████████████████████████████████████ 100%" << std::endl;
        std::cout << std::endl;
        Output::printSuccess("导入成功！");
    }
    
    std::cout << "源文件: " << filePath << std::endl;
    std::cout << "目标实例: " << instance->name << std::endl;
    std::cout << "目标文件: " << destPath << std::endl;
    
    return 0;
}

int exportFile(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    std::string filesStr = options.getOption("f", options.getOption("files"));
    std::string reason = options.getOption("reason", "");
    std::string applyReason = reason.empty() ? "无" : reason;
    
    if (identifier.empty()) {
        Output::printError("请提供实例名称或编码");
        return 2;
    }
    if (filesStr.empty()) {
        Output::printError("请提供要导出的文件路径 (-f 或 --files)");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto instance = db.getDomainInstance(identifier);
    if (!instance) {
        Output::printError("未找到安全域实例: " + identifier);
        return 5;
    }
    
    if (instance->status != "运行中") {
        Output::printError("实例 \"" + instance->name + "\" 不在运行状态，无法导出文件");
        return 7;
    }
    
    auto filePaths = Utils::split(filesStr, ',');
    if (filePaths.empty()) {
        Output::printError("请至少提供一个文件路径");
        return 2;
    }
    
    std::vector<ExportFileItem> fileItems;
    fileItems.reserve(filePaths.size());
    long long totalSize = 0;
    for (const auto& path : filePaths) {
        if (!Utils::fileExists(path)) {
            Output::printError("文件不存在: " + path);
            return 9;
        }
        long long size = Utils::getFileSize(path);
        if (size < 0) {
            Output::printError("无法获取文件大小: " + path);
            return 2;
        }
        std::string hash = Utils::sha256File(path);
        if (hash.empty()) {
            Output::printError("计算文件hash失败: " + path);
            return 2;
        }
        ExportFileItem item;
        item.fileName = Utils::getFileName(path);
        item.filePath = path;
        item.fileHash = hash;
        item.fileSize = size;
        fileItems.push_back(item);
        totalSize += size;
    }
    
    // Create export request
    ExporAudit request;
    request.applyType = 2;
    request.instanceCode = instance->instanceCode.empty()
                           ? std::to_string(instance->id)
                           : instance->instanceCode;
    request.fileCount = static_cast<int>(fileItems.size());
    request.totalFileSize = totalSize;
    request.status = "待审核";
    request.applyTime = Utils::getCurrentTimestamp();
    request.reason = applyReason;
    request.fileItems = fileItems;
    
    if (!db.createExporAudit(request)) {
        Output::printError("创建导出申请失败");
        return 1;
    }
    if (request.applyCode.empty()) {
        request.applyCode = std::to_string(request.id);
        db.updateExporAuditApplyInfo(std::to_string(request.id), request.applyCode, request.applyType);
    }

    request.publicKey = instance->domainPubKey;
    request.applicant = instance->creator;
    
    std::string token;
    auto currentUserInfo = db.getUserByUsername(instance->creator);
    if (currentUserInfo) {
        token = currentUserInfo->token;
    }

    // Direct API call to /api/instanceApply/create (applyType=2)
    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        std::string instanceCode = instance->instanceCode.empty() ? std::to_string(instance->id) : instance->instanceCode;
        std::vector<ApiClient::Client::ApplyFile> applyFiles;
        applyFiles.reserve(fileItems.size());
        for (const auto& item : fileItems) {
            ApiClient::Client::ApplyFile f;
            f.fileName = item.fileName;
            f.filePath = item.filePath;
            f.fileHash = item.fileHash;
            f.fileSize = item.fileSize;
            applyFiles.push_back(f);
        }
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/instanceApply/create");
            return 1;
        }
        auto applyResult = api.createInstanceApply(2, applyReason, instanceCode, applyFiles, token);
        if (!applyResult.ok) {
            Output::printError("调用后端接口失败: 创建导出申请");
            return 1;
        }
        if (applyResult.applyCode.empty()) {
            Output::printError("后端未返回applyCode，无法创建导出申请");
            return 1;
        }
        request.applyCode = applyResult.applyCode;
        request.applyType = 2;
        db.updateExporAuditApplyInfo(std::to_string(request.id), request.applyCode, request.applyType);

        if (!applyResult.fileList.empty() && !request.fileItems.empty()) {
            size_t count = std::min(request.fileItems.size(), applyResult.fileList.size());
            for (size_t i = 0; i < count; ++i) {
                request.fileItems[i].fileCode = applyResult.fileList[i].fileCode;
            }
            db.updateExporAuditFileItems(std::to_string(request.id), request.fileItems);
        }
    }

    // Enqueue mutation to outbox
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(instance->creator);
    
    std::stringstream auditPayload;
    auditPayload << "{\"id\":\"" << JsonHelper::escapeJsonString(std::to_string(request.id))
                 << "\",\"applyCode\":\"" << JsonHelper::escapeJsonString(request.applyCode)
                 << "\",\"applyType\":" << request.applyType
                 << "\",\"instanceCode\":\"" << JsonHelper::escapeJsonString(request.instanceCode)
                 << "\",\"publicKey\":\"" << JsonHelper::escapeJsonString(request.publicKey)
                 << "\",\"applicant\":\"" << JsonHelper::escapeJsonString(request.applicant)
                 << "\",\"fileCount\":" << request.fileCount
                 << ",\"totalFileSize\":" << request.totalFileSize
                 << ",\"status\":\"" << JsonHelper::escapeJsonString(request.status)
                 << "\",\"applyTime\":\"" << JsonHelper::escapeJsonString(request.applyTime)
                 << "\",\"reason\":\"" << JsonHelper::escapeJsonString(request.reason)
                 << "\",\"filePaths\":\"" << JsonHelper::escapeJsonString(JsonHelper::fileItemsToJsonArray(request.fileItems)) << "\"}";
    syncMgr.enqueueMutation("export_audit", std::to_string(request.id), "upsert", auditPayload.str());
    
    auto domainDetail = db.getDomain(instance->domainPubKey);

#if ENABLE_SYNC_API
    syncMgr.startSync();
#endif
    
    std::cout << std::endl;
    Output::printSuccess("文件导出申请已提交！");
    
    std::vector<std::pair<std::string, std::string>> items = {
        {"申请编号", request.applyCode.empty() ? std::to_string(request.id) : request.applyCode},
        {"实例名称", instance->name},
        {"文件数量", std::to_string(request.fileCount)},
        {"文件大小", Output::formatFileSize(request.totalFileSize)},
        {"状态", request.status},
        {"申请时间", request.applyTime},
        {"导出原因", reason.empty() ? "-" : reason}
    };
    Output::printDetailBox("导出申请详情", items);
    
    std::cout << std::endl << "申请导出的文件:" << std::endl;
    for (size_t i = 0; i < fileItems.size(); ++i) {
        std::cout << "  " << (i + 1) << ". " << fileItems[i].fileName << std::endl;
    }
    
    std::cout << std::endl << "请等待安全域创建者审核。" << std::endl;
    
    return 0;
}

int submit(const CommandOptions& options) {
    std::string instanceCode = options.getPositionalArg(0);
    std::string applyCode = options.getOption("apply-code");

    if (instanceCode.empty()) {
        Output::printError("请提供实例编码");
        return 2;
    }
    if (applyCode.empty()) {
        Output::printError("请提供申请编码 (--apply-code)");
        return 2;
    }

    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }

    auto instance = db.getDomainInstance(instanceCode);
    if (!instance) {
        Output::printError("未找到安全域实例: " + instanceCode);
        return 5;
    }
    if (!instance->instanceCode.empty() && instance->instanceCode != instanceCode) {
        Output::printError("请使用实例编码执行 submit 命令");
        return 2;
    }

    auto request = db.getExporAuditByApplyCode(applyCode);
    if (!request) {
        Output::printError("未找到申请: " + applyCode);
        return 5;
    }

    std::string applyLabel;
    if (request->applyType == 1) {
        applyLabel = "进程白名单申请";
    } else if (request->applyType == 2) {
        applyLabel = "文件导出申请";
    } else {
        Output::printError("申请 \"" + applyCode + "\" 类型不受支持: " + std::to_string(request->applyType));
        return 7;
    }

    if (request->instanceCode != instance->instanceCode) {
        Output::printError(applyLabel + " \"" + applyCode + "\" 不属于实例 \"" + instanceCode + "\"");
        return 7;
    }
    if (request->status != "已授权") {
        Output::printError(applyLabel + " \"" + applyCode + "\" 状态为 \"" + request->status + "\"，无法提交");
        return 7;
    }
    if (request->fileItems.empty()) {
        Output::printError(applyLabel + "未包含文件列表");
        return 7;
    }

    auto domain = db.getDomain(instance->domainPubKey);
    if (!domain) {
        Output::printError("未找到实例所属安全域");
        return 5;
    }
    if (domain->publicKey.empty()) {
        Output::printError("安全域公钥为空，无法验证签名");
        return 7;
    }

    if (request->applyType == 1) {
        for (const auto& item : request->fileItems) {
            std::string fileDisplay = item.filePath.empty()
                                      ? (item.fileName.empty() ? "-" : item.fileName)
                                      : item.filePath;
            if (item.fileHash.empty()) {
                Output::printError("进程白名单申请中存在空的 file_hash: " + fileDisplay);
                return 7;
            }
            if (item.approveSig.empty()) {
                Output::printError("进程白名单申请中存在空的 approve_sig: " + fileDisplay);
                return 7;
            }

            std::string verifyError;
            if (!verifyApproveSignatureDirect(item.approveSig,
                                              item.fileHash,
                                              domain->publicKey,
                                              verifyError)) {
                Output::printError("签名验证不通过: " + fileDisplay + " (" + verifyError + ")");
                return 1;
            }
        }

        int trammelDomainId = parseTrammelDomainId(instance->extra);
        if (trammelDomainId <= 0) {
            Output::printError("实例缺少有效的 trammel_domain_id，无法提交进程白名单");
            return 7;
        }

        const auto& mainItem = request->fileItems.front();
        if (mainItem.filePath.empty()) {
            Output::printError("进程白名单申请首项缺少 file_path");
            return 7;
        }

        std::string ioctlError;
        if (!addProcWhitelistByIoctl(trammelDomainId, mainItem.filePath, mainItem.fileHash, ioctlError)) {
            Output::printError("提交内核进程白名单失败: " + mainItem.filePath + " (" + ioctlError + ")");
            return 1;
        }

        std::cout << std::endl;
        Output::printSuccess("进程白名单申请已提交到内核进程白名单。");
        std::cout << "实例编码: " << instance->instanceCode << std::endl;
        std::cout << "申请编号: " << applyCode << std::endl;
        std::cout << "文件数量: " << request->fileItems.size() << std::endl;
        std::cout << "进程路径: " << mainItem.filePath << std::endl;
        return 0;
    }

    for (const auto& item : request->fileItems) {
        if (item.filePath.empty()) {
            Output::printError("文件导出申请中存在空的 file_path");
            return 7;
        }
        if (item.fileHash.empty()) {
            Output::printError("文件导出申请中存在空的 file_hash: " + item.filePath);
            return 7;
        }
        if (item.approveSig.empty()) {
            Output::printError("文件导出申请中存在空的 approve_sig: " + item.filePath);
            return 7;
        }

        std::string verifyError;
        if (!EncryptUtils::verifyApproveSign(item.approveSig,
                                             item.fileHash,
                                             domain->publicKey,
                                             verifyError)) {
            Output::printError("签名验证不通过: " + item.filePath + " (" + verifyError + ")");
            return 1;
        }
    }

    for (const auto& item : request->fileItems) {
        std::string ioctlError;
        if (!addFileWhitelistByIoctl(item.filePath, item.fileHash, ioctlError)) {
            Output::printError("提交内核白名单失败: " + item.filePath + " (" + ioctlError + ")");
            return 1;
        }
    }

    std::cout << std::endl;
    Output::printSuccess("文件导出申请已提交到内核文件白名单。");
    std::cout << "实例编码: " << instance->instanceCode << std::endl;
    std::cout << "申请编号: " << applyCode << std::endl;
    std::cout << "文件数量: " << request->fileItems.size() << std::endl;

    return 0;
}

void printHelp() {
    std::cout << "安全域实例管理命令 (dv instance)" << std::endl;
    std::cout << std::endl;
    std::cout << "操作:" << std::endl;
    std::cout << "  create           创建安全域实例" << std::endl;
    std::cout << "  list             查看实例列表" << std::endl;
    std::cout << "  show             查看实例详情" << std::endl;
    std::cout << "  start            启动安全域实例" << std::endl;
    std::cout << "  delete           删除安全域实例" << std::endl;
    std::cout << "  add-whitelist    添加应用白名单" << std::endl;
    std::cout << "  remove-whitelist 移除应用白名单" << std::endl;
    std::cout << "  import           导入文件至实例" << std::endl;
    std::cout << "  export           申请导出文件" << std::endl;
    std::cout << "  submit           提交已授权申请到内核白名单" << std::endl;
    std::cout << std::endl;
    std::cout << "create 选项:" << std::endl;
    std::cout << "  -d, --domain <安全域>  所属安全域 (必填)" << std::endl;
    std::cout << "  -n, --name <名称>      实例名称 (必填)" << std::endl;
    std::cout << "  --duration <时长>      实例时长，单位为月 (必填)" << std::endl;
    std::cout << "  --disk <路径>          磁盘分区路径 (必填)" << std::endl;
    std::cout << "  --whitelist <路径>     申请文件路径列表，逗号分隔" << std::endl;
    std::cout << std::endl;
    std::cout << "list 选项:" << std::endl;
    std::cout << "  -d, --domain <安全域>  筛选指定安全域" << std::endl;
    std::cout << "  --status <状态>        按状态筛选" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" --duration 3 --disk /data/safebox" << std::endl;
    std::cout << "  dv instance list" << std::endl;
    std::cout << "  dv instance show \"开发实例1\"" << std::endl;
    std::cout << "  dv instance start \"开发实例1\"" << std::endl;
    std::cout << "  dv instance start \"开发实例1\" --domain-key \"BASE64_SKEY\"" << std::endl;
    std::cout << "  dv instance export \"开发实例1\" -f \"/data/report.pdf\" --reason \"项目汇报\"" << std::endl;
    std::cout << "  dv instance submit I17736332200549411 --apply-code A17736445887554824" << std::endl;
}

void printActionHelp(const std::string& action) {
    if (action == "create") {
        std::cout << "创建安全域实例 (dv instance create)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv instance create [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -d, --domain <安全域>  所属安全域名称或公钥 (必填)" << std::endl;
        std::cout << "  -n, --name <名称>      实例名称 (必填)" << std::endl;
        std::cout << "  --duration <时长>      实例时长，单位为月 (必填)" << std::endl;
        std::cout << "  --disk <路径>          磁盘分区路径 (必填)" << std::endl;
        std::cout << "  --whitelist <路径>     申请文件路径列表，逗号分隔" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv instance create -d \"研发数据域\" -n \"开发实例1\" --duration 3 --disk /data/safebox" << std::endl;
        std::cout << "  dv instance create -d \"财务域\" -n \"财务实例\" --duration 6 --disk D:\\safebox --whitelist D:\\files\\a.xlsx,D:\\files\\b.docx" << std::endl;
    } else if (action == "list") {
        std::cout << "查看实例列表 (dv instance list)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv instance list [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -d, --domain <安全域>  筛选指定安全域" << std::endl;
        std::cout << "  --status <状态>        按状态筛选: running/closed/pending" << std::endl;
        std::cout << "  --format <格式>        输出格式: table/json" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv instance list" << std::endl;
        std::cout << "  dv instance list -d \"研发数据域\"" << std::endl;
        std::cout << "  dv instance list --status running" << std::endl;
    } else if (action == "show") {
        std::cout << "查看实例详情 (dv instance show)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv instance show <实例名称或编码> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv instance show \"开发实例1\"" << std::endl;
    } else if (action == "start") {
        std::cout << "启动安全域实例 (dv instance start)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv instance start <实例名称或编码> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --domain-key <base64>  保存到实例 extra.forwarded_skey 的 base64 字符串" << std::endl;
        std::cout << std::endl;
        std::cout << "说明: --domain-key 为密文，启动期间会解密到内存中，明文不会落盘保存。" << std::endl;
        std::cout << std::endl;
        std::cout << "注意: 只有状态为\"已授权\"的实例才能启动。" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv instance start \"开发实例1\"" << std::endl;
        std::cout << "  dv instance start \"开发实例1\" --domain-key \"BASE64_SKEY\"" << std::endl;
    } else if (action == "delete") {
        std::cout << "删除安全域实例 (dv instance delete)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv instance delete <实例名称或编码> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --force  跳过确认提示" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv instance delete \"开发实例1\"" << std::endl;
        std::cout << "  dv instance delete \"开发实例1\" --force" << std::endl;
    } else if (action == "add-whitelist") {
        std::cout << "添加应用白名单 (dv instance add-whitelist)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv instance add-whitelist <实例名称或编码> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -p, --path <路径>  要添加的应用程序路径 (必填)" << std::endl;
        std::cout << "  --reason <原因>    申请原因 (可选)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv instance add-whitelist \"开发实例1\" --path \"C:\\\\Program Files\\\\App\\\\app.exe\"" << std::endl;
    } else if (action == "remove-whitelist") {
        std::cout << "移除应用白名单 (dv instance remove-whitelist)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv instance remove-whitelist <实例名称或编码> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -p, --path <路径>  要移除的应用程序路径或名称 (必填)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv instance remove-whitelist \"开发实例1\" --path \"C:\\\\Program Files\\\\App\\\\app.exe\"" << std::endl;
    } else if (action == "import") {
        std::cout << "导入文件至实例 (dv instance import)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv instance import <实例名称或编码> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -f, --file <文件路径>  要导入的文件路径 (必填，可多次指定)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv instance import \"开发实例1\" -f /path/to/file.docx" << std::endl;
        std::cout << "  dv instance import \"开发实例1\" -f file1.xlsx -f file2.pdf" << std::endl;
    } else if (action == "export") {
        std::cout << "申请导出文件 (dv instance export)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv instance export <实例名称或编码> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -f, --file <文件路径>  要导出的文件路径 (必填，可多次指定)" << std::endl;
        std::cout << "  --reason <原因>        导出原因" << std::endl;
        std::cout << std::endl;
        std::cout << "注意: 文件导出需要安全域创建者审核。" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv instance export \"开发实例1\" -f /data/report.pdf --reason \"项目汇报\"" << std::endl;
    } else if (action == "submit") {
        std::cout << "提交已授权申请到内核白名单 (dv instance submit)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv instance submit <实例编码> --apply-code <申请编码>" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --apply-code <申请编码>  已授权的申请编码 (支持文件导出/进程白名单) (必填)" << std::endl;
        std::cout << std::endl;
        std::cout << "说明: 命令会校验 file_paths 中的 approve_sig；文件导出申请会逐项写入文件白名单，"
                  << "进程白名单申请只对首项写入进程白名单。" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv instance submit I17736332200549411 --apply-code A17736445887554824" << std::endl;
    } else {
        printHelp();
    }
}

} // namespace InstanceCommands
