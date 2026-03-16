#include "DomainCommands.h"
#include "AuthCommands.h"
#include "db/Database.h"
#include "utils/TablePrinter.h"
#include "utils/Utils.h"
#include "utils/JsonHelper.h"
#include "crypto/EncryptUtils.h"
#include "net/ApiClient.h"
#include "net/SyncManager.h"
#include <iostream>
#include <atomic>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <sstream>
#include <set>
#include <thread>

namespace DomainCommands {

namespace {
std::string payerFromPayType(int payType) {
    if (payType == 1) return "创建者";
    if (payType == 2) return "使用者";
    return "";
}

uintmax_t safeFileSize(const std::string& path) {
    std::error_code ec;
    auto size = std::filesystem::file_size(path, ec);
    if (ec) {
        return 0;
    }
    return size;
}

void printEncryptProgressLine(int percent) {
    const int width = 40;
    int clamped = std::max(0, std::min(100, percent));
    int filled = (clamped * width) / 100;
    std::string bar(static_cast<size_t>(filled), '#');
    bar += std::string(static_cast<size_t>(width - filled), ' ');
    std::cout << "\r" << bar << " " << clamped << "%" << std::flush;
}

int calculateEncryptPercent(uintmax_t outputBytes, uintmax_t inputBytes) {
    double denominator = std::max<uintmax_t>(1, inputBytes);
    double ratio = static_cast<double>(outputBytes) / static_cast<double>(denominator);
    int percent = static_cast<int>(std::max(1.0, ratio * 100.0));
    return std::max(1, std::min(99, percent));
}

std::string domainStatusFromBackend(int status) {
    if (status == 1) return "运行中";
    if (status == 0) return "已关闭";
    return "未知";
}
}

int execute(const std::string& action, const CommandOptions& options) {
    if (action.empty()) {
        printHelp();
        return 0;
    }
    
    if (options.help) {
        printActionHelp(action);
        return 0;
    }
    
    // Domain operations require login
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
    } else if (action == "close") {
        return close(options);
    } else if (action == "add-user") {
        return addUser(options);
    } else if (action == "remove-user") {
        return removeUser(options);
    } else if (action == "encrypt") {
        return encrypt(options);
    } else {
        Output::printError("未知操作: " + action);
        printHelp();
        return 2;
    }
}

int create(const CommandOptions& options) {
    std::string name = options.getOption("n", options.getOption("name"));
    std::string payer = options.getOption("payer");
    std::string desc = options.getOption("desc", options.getOption("description", ""));
    std::string users = options.getOption("users", "");
    
    if (name.empty()) {
        Output::printError("请提供安全域名称 (-n 或 --name)");
        return 2;
    }
    if (payer.empty()) {
        Output::printError("请提供费用承担方 (--payer): 创建者 或 使用者");
        return 2;
    }
    if (payer != "创建者" && payer != "使用者") {
        Output::printError("费用承担方必须是“创建者”或“使用者” (--payer)");
        return 2;
    }
    
    std::string currentUser = AuthCommands::getCurrentUser();
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    // Check if domain with same name exists
    auto existingDomain = db.findDomainByIdentifier(name);
    if (existingDomain) {
        Output::printError("安全域名称 \"" + name + "\" 已存在");
        return 6;
    }
    
    // Generate key pair using EncryptUtils
    auto keyPair = EncryptUtils::generateKeyPair();
    if (keyPair.publicKey.empty() || keyPair.privateKey.empty()) {
        Output::printError("生成密钥对失败");
        return 1;
    }
    std::string pubKey = keyPair.publicKey;
    std::string privateKey = keyPair.privateKey;
    
    std::string createdAt = Utils::getCurrentTimestamp();
    
    // Create domain
    Domain domain;
    domain.id = 0;
    domain.name = name;
    domain.creator = currentUser;
    domain.status = "运行中";
    domain.payer = payer;
    domain.description = desc;
    domain.publicKey = pubKey;
    domain.privateKey = privateKey;
    domain.createdAt = createdAt;
    domain.updatedAt = createdAt;
    
    auto& api = ApiClient::Client::instance();
    std::string token;
    if (api.enabled()) {
        auto currentUserInfo = db.getUserByUsername(currentUser);
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }
    }

    // Parse visible users and enrich via /api/user/searchUserByName
    if (!users.empty()) {
        auto userList = Utils::split(users, ',');
        if (api.enabled() && token.empty()) {
            Output::printError("缺少登录token，无法通过 /api/user/searchUserByName 查询可见用户");
            return 1;
        }
        for (const auto& u : userList) {
            VisibleUser vu;
            vu.publicKey = pubKey;
            vu.account = u;
            if (api.enabled()) {
                auto searchResult = api.userSearch(token, u);
                if (!searchResult.ok || !searchResult.info.exist) {
                    Output::printError("用户搜索失败或用户不存在: " + u);
                    return 1;
                }
                vu.authUserId = searchResult.info.authUserId;
                vu.authUserName = searchResult.info.authUserName;
                if (!vu.authUserName.empty()) {
                    vu.account = vu.authUserName;
                }
            }
            domain.visibleUsers.push_back(vu);
        }
    }

    // Direct API call to create domain
    if (api.enabled()) {
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/domain/create");
            return 1;
        }
        auto createResult = api.createDomain(domain, domain.visibleUsers, token);
        if (!createResult.ok) {
            std::string err = createResult.error.empty() ? "" : (": " + createResult.error);
            Output::printError("调用后端接口失败: 创建安全域" + err);
            return 1;
        }
        if (!createResult.domainCode.empty()) {
            domain.domainCode = createResult.domainCode;
        }
    }

    if (!db.addDomain(domain)) {
        Output::printError("创建安全域失败");
        return 1;
    }

    // Enqueue mutation to outbox for sync
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    // Build domain payload JSON
    std::stringstream payloadSs;
    payloadSs << "{\"id\":\"" << JsonHelper::escapeJsonString(std::to_string(domain.id))
              << "\",\"domainCode\":\"" << JsonHelper::escapeJsonString(domain.domainCode)
              << "\",\"name\":\"" << JsonHelper::escapeJsonString(domain.name)
              << "\",\"creator\":\"" << JsonHelper::escapeJsonString(domain.creator)
              << "\",\"status\":\"" << JsonHelper::escapeJsonString(domain.status)
              << "\",\"payer\":\"" << JsonHelper::escapeJsonString(domain.payer)
              << "\",\"description\":\"" << JsonHelper::escapeJsonString(domain.description)
              << "\",\"pubKey\":\"" << JsonHelper::escapeJsonString(domain.publicKey)
              << "\",\"createdAt\":\"" << JsonHelper::escapeJsonString(domain.createdAt)
              << "\",\"updatedAt\":\"" << JsonHelper::escapeJsonString(domain.updatedAt) << "\"}";
    
    syncMgr.enqueueMutation("domain", pubKey, "upsert", payloadSs.str());

    if (!domain.visibleUsers.empty()) {
        for (const auto& vu : domain.visibleUsers) {
            std::stringstream vuPayload;
            vuPayload << "{\"publicKey\":\"" << JsonHelper::escapeJsonString(pubKey)
                      << "\",\"account\":\"" << JsonHelper::escapeJsonString(vu.account)
                      << "\",\"authUserId\":\"" << JsonHelper::escapeJsonString(vu.authUserId)
                      << "\",\"authUserName\":\"" << JsonHelper::escapeJsonString(vu.authUserName) << "\"}";
            syncMgr.enqueueMutation("visible_user", pubKey + "_" + vu.account, "upsert", vuPayload.str());
        }
    }

#if ENABLE_SYNC_API
    syncMgr.startSync();
#endif
    
    // Print success message
    std::cout << std::endl;
    Output::printSuccess("安全域创建成功！");

    std::string displayDomainCode = domain.domainCode.empty() ? pubKey : domain.domainCode;
    
    std::vector<std::pair<std::string, std::string>> items = {
        {"安全域编码", displayDomainCode},
        {"名称", name},
        {"公钥", pubKey},
        {"创建者", currentUser},
        {"状态", "运行中"},
        {"费用承担方", Utils::payerToDisplay(payer)},
        {"创建时间", createdAt},
        {"描述", desc.empty() ? "-" : desc}
    };
    
    if (!domain.visibleUsers.empty()) {
        std::string userStr;
        for (size_t i = 0; i < domain.visibleUsers.size(); ++i) {
            if (i > 0) userStr += ", ";
            userStr += domain.visibleUsers[i].account;
        }
        items.push_back({"可见用户", userStr});
    }
    
    Output::printDetailBox("安全域详情", items);
    
    return 0;
}

int list(const CommandOptions& options) {
    std::string statusFilter = options.getOption("status", "");
    std::string format = options.format;
    
    // Convert status filter
    if (statusFilter == "running") statusFilter = "运行中";
    else if (statusFilter == "closed") statusFilter = "已关闭";
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    std::string currentUser = AuthCommands::getCurrentUser();

    // Pull remote domain list. Existing local domains are matched by domain_code and
    // only status/description are refreshed to avoid clobbering local fields.
    auto& api = ApiClient::Client::instance();
    bool hasRemoteAccessibleSet = false;
    std::set<std::string> remoteAccessiblePubKeys;
    if (api.enabled()) {
        std::string token;
        auto userInfo = db.getUserByUsername(currentUser);
        if (userInfo) {
            token = userInfo->token;
        }
        if (!token.empty()) {
            hasRemoteAccessibleSet = true;
            std::set<std::string> syncedDomainPubKeys;
            for (int creatorType : {1, 2}) {
                auto listResult = api.listDomains(token, 1, -1, creatorType);
                if (!listResult.ok || listResult.domains.empty()) {
                    continue;
                }
                for (const auto& remote : listResult.domains) {
                    if (remote.domainPubKey.empty()) {
                        continue;
                    }
                    remoteAccessiblePubKeys.insert(remote.domainPubKey);
                    if (!syncedDomainPubKeys.insert(remote.domainPubKey).second) {
                        continue;
                    }

                    Domain domain;
                    bool hasExisting = false;
                    if (!remote.domainCode.empty()) {
                        auto existingDetail = db.getDomain(remote.domainCode);
                        if (existingDetail) {
                            domain = *existingDetail;
                            hasExisting = true;
                        }
                    }

                    if (!hasExisting) {
                        domain.id = 0;
                        domain.domainCode = remote.domainCode;
                        if (!remote.domainName.empty()) {
                            domain.name = remote.domainName;
                        }
                        domain.creator = "";
                        domain.status = domainStatusFromBackend(remote.domainStatus);
                        domain.payer = "";
                        domain.description = "";
                        domain.privateKey = "";
                        domain.publicKey = remote.domainPubKey;
                        domain.createdAt = Utils::getCurrentTimestamp();
                        domain.updatedAt = Utils::getCurrentTimestamp();
                    }

                    // Fetch detail to backfill fields missing in /api/domain/list:
                    // description(remarks) for existing records, and full fields for new records.
                    std::string detailCode = remote.domainCode;
                    if (detailCode.empty()) {
                        detailCode = domain.domainCode;
                    }
                    std::string remoteDescription;
                    std::string remoteStatus = domainStatusFromBackend(remote.domainStatus);
                    bool hasRemoteDescription = false;
                    if (!detailCode.empty()) {
                        auto detailResult = api.detailDomainInfo(token, detailCode, 1);
                        if (detailResult.ok) {
                            remoteStatus = domainStatusFromBackend(detailResult.domainStatus);
                            remoteDescription = detailResult.remarks;
                            hasRemoteDescription = true;
                            if (!hasExisting) {
                                if (!detailResult.domainName.empty()) {
                                    domain.name = detailResult.domainName;
                                }
                                if (!detailResult.domainPubKey.empty()) {
                                    domain.publicKey = detailResult.domainPubKey;
                                }
                                if (!detailResult.userName.empty()) {
                                    domain.creator = detailResult.userName;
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
                        }
                    }

                    if (hasExisting) {
                        domain.status = remoteStatus;
                        if (hasRemoteDescription) {
                            domain.description = remoteDescription;
                        }
                        domain.updatedAt = Utils::getCurrentTimestamp();
                        if (creatorType == 2 && !currentUser.empty()) {
                            bool hasCurrentUserVisibility = false;
                            for (const auto& vu : domain.visibleUsers) {
                                if (vu.account == currentUser) {
                                    hasCurrentUserVisibility = true;
                                    break;
                                }
                            }
                            if (!hasCurrentUserVisibility) {
                                VisibleUser visibleUser;
                                visibleUser.publicKey = domain.publicKey;
                                visibleUser.account = currentUser;
                                domain.visibleUsers.push_back(visibleUser);
                            }
                        }
                        db.updateDomain(domain.publicKey, domain);
                    } else {
                        domain.status = remoteStatus;
                        if (hasRemoteDescription) {
                            domain.description = remoteDescription;
                        }
                        if (creatorType == 2 && !currentUser.empty()) {
                            bool hasCurrentUserVisibility = false;
                            for (const auto& vu : domain.visibleUsers) {
                                if (vu.account == currentUser) {
                                    hasCurrentUserVisibility = true;
                                    break;
                                }
                            }
                            if (!hasCurrentUserVisibility) {
                                VisibleUser visibleUser;
                                visibleUser.publicKey = domain.publicKey;
                                visibleUser.account = currentUser;
                                domain.visibleUsers.push_back(visibleUser);
                            }
                        }
                        db.addDomain(domain);
                    }
                }
            }
        }
    }

    auto domains = db.getDomains();
    
    // Filter domains based on user access
    std::vector<Domain> filteredDomains;
    for (const auto& domain : domains) {
        // Apply status filter
        if (!statusFilter.empty() && domain.status != statusFilter) {
            continue;
        }
        
        // Check access:
        // 1) If remote /api/domain/list was called successfully in this run, trust that
        //    returned pubkey set (creatorType=1/2) as the authoritative visible set.
        // 2) Fallback to local creator/visible_user check when remote set is unavailable.
        bool canAccess = false;
        if (hasRemoteAccessibleSet) {
            canAccess = remoteAccessiblePubKeys.find(domain.publicKey) != remoteAccessiblePubKeys.end();
        } else {
            if (domain.creator == currentUser) {
                canAccess = true;
            } else {
                for (const auto& vu : domain.visibleUsers) {
                    if (vu.account == currentUser) {
                        canAccess = true;
                        break;
                    }
                }
            }
        }
        
        if (canAccess || currentUser.empty()) {
            filteredDomains.push_back(domain);
        }
    }
    
    std::cout << std::endl;
    std::cout << "安全域列表 (共 " << filteredDomains.size() << " 个)" << std::endl;
    
    if (filteredDomains.empty()) {
        Output::printInfo("暂无安全域数据。");
        return 0;
    }
    
    TablePrinter table;
    table.setHeaders({"#", "安全域编码", "名称", "公钥", "状态", "创建时间"});

    int index = 1;
    for (const auto& domain : filteredDomains) {
        std::string status = domain.status.empty() ? "未知" : domain.status;
        table.addRow({
            std::to_string(index++),
            domain.domainCode,
            domain.name,
            domain.publicKey,
            status,
            domain.createdAt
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
    std::string currentUser = AuthCommands::getCurrentUser();
    
    if (identifier.empty()) {
        Output::printError("请提供安全域名称或公钥");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto domain = db.findDomainByIdentifier(identifier);
    if (!domain) {
        Output::printError("未找到安全域: " + identifier);
        return 5;
    }

    auto detail = db.getDomain(domain->publicKey);
    if (!detail) {
        Output::printError("无法获取安全域详情");
        return 5;
    }

    bool isCreator = (detail->creator == currentUser);
    if (!isCreator) {
        section = "info";
    }

    // Probe backend /api/domain/detail and only refresh local status/description.
    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        std::string token;
        auto userInfo = db.getUserByUsername(AuthCommands::getCurrentUser());
        if (userInfo) {
            token = userInfo->token;
        }
        std::string domainCode = detail->domainCode.empty() ? domain->domainCode : detail->domainCode;
        if (domainCode.empty()) {
            domainCode = domain->publicKey;
        }
        if (!token.empty() && !domainCode.empty()) {
            auto detailResult = api.detailDomainInfo(token, domainCode, 1);
            if (detailResult.ok) {
                detail->status = domainStatusFromBackend(detailResult.domainStatus);
                detail->description = detailResult.remarks;

                if (!detailResult.visibleUsers.empty()) {
                    detail->visibleUsers = detailResult.visibleUsers;
                    for (auto& vu : detail->visibleUsers) {
                        vu.publicKey = detail->publicKey;
                        if (vu.account.empty()) {
                            vu.account = vu.authUserName;
                        }
                    }
                }

                db.updateDomainStatusAndDescription(detail->publicKey, detail->status, detail->description);
            }
        }
    }
    
    std::cout << std::endl;
    std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;
    std::cout << "                        安全域详情" << std::endl;
    std::cout << "═══════════════════════════════════════════════════════════════" << std::endl;
    
    // Basic info section
    if (section == "all" || section == "info") {
        Output::printSectionHeader("基本信息");

        std::string displayDomainCode = detail->domainCode.empty() ? detail->publicKey : detail->domainCode;
        
        std::vector<std::pair<std::string, std::string>> items = {
            {"安全域编码", displayDomainCode},
            {"名称", detail->name},
            {"公钥", detail->publicKey},
            {"创建者", detail->creator},
            {"状态", detail->status},
            {"费用承担方", Utils::payerToDisplay(detail->payer)},
            {"创建时间", detail->createdAt},
            {"描述", detail->description.empty() ? "-" : detail->description}
        };
        Output::printDetailBox("基本信息", items);
    }
    
    // Visible users section (creator only)
    if (section == "all" || section == "users") {
        Output::printSectionHeader("可见用户列表");
        std::cout << "(共 " << detail->visibleUsers.size() << " 人)" << std::endl;
        
        if (detail->visibleUsers.empty()) {
            Output::printInfo("暂无可见用户。");
        } else {
            TablePrinter table;
            table.setHeaders({"#", "账号"});
            int idx = 1;
            for (const auto& user : detail->visibleUsers) {
                table.addRow({std::to_string(idx++), user.account});
            }
            table.print();
        }
    }
    
    // Instances section (creator only)
    if (section == "all" || section == "instances") {
        auto instances = detail->domainInstances;
        
        Output::printSectionHeader("安全域实例列表");
        std::cout << "(共 " << instances.size() << " 个)" << std::endl;
        
        if (instances.empty()) {
            Output::printInfo("暂无安全域实例。");
        } else {
            TablePrinter table;
            table.setHeaders({"#", "实例编码", "实例名称", "状态", "创建时间"});
            int idx = 1;
            for (const auto& inst : instances) {
                table.addRow({
                    std::to_string(idx++),
                    inst.instanceCode,
                    inst.name,
                    inst.status,
                    inst.createdAt
                });
            }
            table.print();
        }
    }
    
    // Export requests section (creator only)
    if (section == "all" || section == "exports") {
        auto exports = db.getPendingExporAudits(detail->publicKey);
        
        Output::printSectionHeader("文件导出申请列表");
        std::cout << "(共 " << exports.size() << " 个)" << std::endl;
        
        if (exports.empty()) {
            Output::printInfo("暂无文件导出申请。");
        } else {
            TablePrinter table;
            table.setHeaders({"#", "申请编号", "申请方", "文件数量", "状态", "申请时间"});
            int idx = 1;
            for (const auto& exp : exports) {
                table.addRow({
                    std::to_string(idx++),
                    exp.applyCode.empty() ? std::to_string(exp.id) : exp.applyCode,
                    exp.applicant.empty() ? "-" : exp.applicant,
                    std::to_string(exp.fileCount),
                    exp.status,
                    exp.applyTime
                });
            }
            table.print();
        }
    }
    
    return 0;
}

int close(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    bool force = options.force;
    
    if (identifier.empty()) {
        Output::printError("请提供安全域名称或公钥");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto domain = db.findDomainByIdentifier(identifier);
    if (!domain) {
        Output::printError("未找到安全域: " + identifier);
        return 5;
    }
    
    auto detail = db.getDomain(domain->publicKey);
    if (!detail) {
        Output::printError("无法获取安全域详情");
        return 5;
    }
    
    // Check permission
    std::string currentUser = AuthCommands::getCurrentUser();
    if (detail->creator != currentUser) {
        Output::printError("只有安全域创建者才能关闭安全域");
        return 4;
    }
    
    if (detail->status == "已关闭") {
        Output::printInfo("安全域 \"" + detail->name + "\" 已经是关闭状态。");
        return 0;
    }
    
    // Confirm
    if (!force) {
        std::cout << std::endl;
        if (!Output::confirm("确认关闭安全域 \"" + detail->name + "\"？", false)) {
            Output::printInfo("操作已取消。");
            return 0;
        }
    }
    
    // Direct API call to /api/domain/disable
    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        std::string token;
        auto userInfo = db.getUserByUsername(currentUser);
        if (userInfo) {
            token = userInfo->token;
        }
        std::string domainCode = detail->domainCode.empty() ? domain->domainCode : detail->domainCode;
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/domain/disable");
            return 1;
        }
        if (domainCode.empty()) {
            Output::printError("domainCode为空，无法调用 /api/domain/disable");
            return 1;
        }
        if (!api.disableDomain(token, domainCode)) {
            Output::printError("调用后端接口失败: 关闭安全域");
            return 1;
        }
    }

    // Update domain status
    if (!db.updateDomainStatus(detail->publicKey, "已关闭")) {
        Output::printError("关闭安全域失败");
        return 1;
    }

    // Enqueue mutations to outbox
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    std::stringstream domainPayload;
    domainPayload << "{\"pubKey\":\"" << JsonHelper::escapeJsonString(detail->publicKey)
                  << "\",\"status\":\"已关闭\",\"updatedAt\":\"" << JsonHelper::escapeJsonString(Utils::getCurrentTimestamp()) << "\"}";
    syncMgr.enqueueMutation("domain", detail->publicKey, "upsert", domainPayload.str());

#if ENABLE_SYNC_API
    syncMgr.startSync();
#endif
    
    std::cout << std::endl;
    Output::printSuccess("安全域 \"" + detail->name + "\" 已关闭。");
    
    return 0;
}

int addUser(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    std::string user = options.getOption("u", options.getOption("user"));
    
    if (identifier.empty()) {
        Output::printError("请提供安全域名称或公钥");
        return 2;
    }
    if (user.empty()) {
        Output::printError("请提供要添加的用户账号 (-u 或 --user)");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto domain = db.findDomainByIdentifier(identifier);
    if (!domain) {
        Output::printError("未找到安全域: " + identifier);
        return 5;
    }
    
    auto detail = db.getDomain(domain->publicKey);
    if (!detail) {
        Output::printError("无法获取安全域详情");
        return 5;
    }
    
    // Check permission
    std::string currentUser = AuthCommands::getCurrentUser();
    if (detail->creator != currentUser) {
        Output::printError("只有安全域创建者才能添加可见用户");
        return 4;
    }
    
    // Check if user already exists
    for (const auto& vu : detail->visibleUsers) {
        if (vu.account == user) {
            Output::printError("用户 \"" + user + "\" 已在可见用户列表中");
            return 6;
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

    // Resolve user info from local DB first, then /api/user/searchUserByName
    VisibleUser newUser;
    newUser.publicKey = detail->publicKey;
    newUser.account = user;

    bool foundLocal = false;
    auto localUser = db.getUserByUsername(user);
    if (localUser) {
        newUser.authUserId = localUser->authUserId;
        newUser.authUserName = localUser->authUserName;
        if (!newUser.authUserName.empty()) {
            newUser.account = newUser.authUserName;
        }
        foundLocal = !newUser.authUserId.empty() || !newUser.authUserName.empty();
    }

    if (!foundLocal) {
        if (!api.enabled()) {
            Output::printError("本地未找到用户信息，且后端接口未启用，无法添加可见用户");
            return 1;
        }
        if (token.empty()) {
            Output::printError("缺少登录token，无法调用 /api/user/searchUserByName");
            return 1;
        }
        auto searchResult = api.userSearch(token, user);
        if (!searchResult.ok || !searchResult.info.exist) {
            Output::printError("添加可见用户失败，未找到用户: " + user);
            return 1;
        }
        newUser.authUserId = searchResult.info.authUserId;
        newUser.authUserName = searchResult.info.authUserName;
        if (!newUser.authUserName.empty()) {
            newUser.account = newUser.authUserName;
        }
    }

    detail->visibleUsers.push_back(newUser);
    
    // Direct API call to /api/domain/update with full visible users
    if (api.enabled()) {
        std::string domainCode = detail->domainCode.empty() ? domain->domainCode : detail->domainCode;
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/domain/update");
            return 1;
        }
        if (domainCode.empty()) {
            Output::printError("domainCode为空，无法调用 /api/domain/update");
            return 1;
        }
        if (!api.updateDomainVisibleUsers(token, domainCode, detail->visibleUsers)) {
            Output::printError("调用后端接口失败: 添加可见用户");
            return 1;
        }
    }

    if (!db.updateDomain(detail->publicKey, *detail)) {
        Output::printError("添加用户失败");
        return 1;
    }

    // Enqueue mutation to outbox
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    std::stringstream vuPayload;
    vuPayload << "{\"publicKey\":\"" << JsonHelper::escapeJsonString(detail->publicKey)
              << "\",\"account\":\"" << JsonHelper::escapeJsonString(newUser.account)
              << "\",\"authUserId\":\"" << JsonHelper::escapeJsonString(newUser.authUserId)
              << "\",\"authUserName\":\"" << JsonHelper::escapeJsonString(newUser.authUserName) << "\"}";
    syncMgr.enqueueMutation("visible_user", detail->publicKey + "_" + newUser.account, "upsert", vuPayload.str());

#if ENABLE_SYNC_API
    syncMgr.startSync();
#endif
    
    std::cout << std::endl;
    Output::printSuccess("已将用户 \"" + user + "\" 添加到安全域 \"" + detail->name + "\" 的可见用户列表。");
    
    std::cout << std::endl << "当前可见用户: ";
    for (size_t i = 0; i < detail->visibleUsers.size(); ++i) {
        if (i > 0) std::cout << ", ";
        std::cout << detail->visibleUsers[i].account;
    }
    std::cout << std::endl;
    
    return 0;
}

int removeUser(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    std::string user = options.getOption("u", options.getOption("user"));
    
    if (identifier.empty()) {
        Output::printError("请提供安全域名称或公钥");
        return 2;
    }
    if (user.empty()) {
        Output::printError("请提供要移除的用户账号 (-u 或 --user)");
        return 2;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto domain = db.findDomainByIdentifier(identifier);
    if (!domain) {
        Output::printError("未找到安全域: " + identifier);
        return 5;
    }
    
    auto detail = db.getDomain(domain->publicKey);
    if (!detail) {
        Output::printError("无法获取安全域详情");
        return 5;
    }
    
    // Check permission
    std::string currentUser = AuthCommands::getCurrentUser();
    if (detail->creator != currentUser) {
        Output::printError("只有安全域创建者才能移除可见用户");
        return 4;
    }
    
    // Find and remove user
    bool found = false;
    for (auto it = detail->visibleUsers.begin(); it != detail->visibleUsers.end(); ++it) {
        if (it->account == user) {
            detail->visibleUsers.erase(it);
            found = true;
            break;
        }
    }
    
    if (!found) {
        Output::printError("用户 \"" + user + "\" 不在可见用户列表中");
        return 5;
    }
    
    // Direct API call to /api/domain/update with full visible users
    auto& api = ApiClient::Client::instance();
    if (api.enabled()) {
        std::string token;
        auto currentUserInfo = db.getUserByUsername(currentUser);
        if (currentUserInfo) {
            token = currentUserInfo->token;
        }
        std::string domainCode = detail->domainCode.empty() ? domain->domainCode : detail->domainCode;
        if (token.empty()) {
            Output::printError("未获取到token，无法调用 /api/domain/update");
            return 1;
        }
        if (domainCode.empty()) {
            Output::printError("domainCode为空，无法调用 /api/domain/update");
            return 1;
        }
        if (!api.updateDomainVisibleUsers(token, domainCode, detail->visibleUsers)) {
            Output::printError("调用后端接口失败: 移除可见用户");
            return 1;
        }
    }

    if (!db.updateDomain(detail->publicKey, *detail)) {
        Output::printError("移除用户失败");
        return 1;
    }

    // Enqueue delete mutation to outbox
    auto& syncMgr = SyncManager::getInstance();
    syncMgr.setAccount(currentUser);
    
    std::stringstream vuPayload;
    vuPayload << "{\"publicKey\":\"" << JsonHelper::escapeJsonString(detail->publicKey)
              << "\",\"account\":\"" << JsonHelper::escapeJsonString(user) << "\"}";
    syncMgr.enqueueMutation("visible_user", detail->publicKey + "_" + user, "delete", vuPayload.str());

#if ENABLE_SYNC_API
    syncMgr.startSync();
#endif
    
    std::cout << std::endl;
    Output::printSuccess("已将用户 \"" + user + "\" 从安全域 \"" + detail->name + "\" 的可见用户列表中移除。");
    
    std::cout << std::endl << "当前可见用户: ";
    if (detail->visibleUsers.empty()) {
        std::cout << "(无)";
    } else {
        for (size_t i = 0; i < detail->visibleUsers.size(); ++i) {
            if (i > 0) std::cout << ", ";
            std::cout << detail->visibleUsers[i].account;
        }
    }
    std::cout << std::endl;
    
    return 0;
}

int encrypt(const CommandOptions& options) {
    std::string identifier = options.getPositionalArg(0);
    std::string filePath = options.getOption("f", options.getOption("file"));
    std::string outputPath = options.getOption("o", options.getOption("output", ""));
    
    if (identifier.empty()) {
        Output::printError("请提供目标安全域名称或公钥");
        return 2;
    }
    if (filePath.empty()) {
        Output::printError("请提供要加密的文件路径 (-f 或 --file)");
        return 2;
    }
    
    if (!Utils::fileExists(filePath)) {
        Output::printError("文件不存在: " + filePath);
        return 9;
    }
    
    Database& db = Database::getInstance();
    if (!db.open()) {
        Output::printError("无法连接到数据库");
        return 1;
    }
    
    auto domain = db.findDomainByIdentifier(identifier);
    if (!domain) {
        Output::printError("未找到安全域: " + identifier);
        return 5;
    }
    
    auto detail = db.getDomain(domain->publicKey);
    if (!detail) {
        Output::printError("无法获取安全域详情");
        return 5;
    }
    
    if (detail->status != "运行中") {
        Output::printError("安全域 \"" + detail->name + "\" 不在运行状态，无法加密文件");
        return 7;
    }
    
    // Generate unique output path
    if (outputPath.empty()) {
        outputPath = EncryptUtils::generateSealedPath(filePath, "");
    } else {
        outputPath = EncryptUtils::ensureUniquePath(outputPath);
    }
    
    // Perform real encryption using EncryptUtils
    std::cout << std::endl;
    std::cout << "正在加密文件..." << std::endl;

    uintmax_t inputBytes = safeFileSize(filePath);
    std::atomic<bool> encryptDone(false);
    std::atomic<int> encryptResult(1);

    std::thread worker([&]() {
        encryptResult.store(EncryptUtils::encryptFile(filePath, outputPath, detail->publicKey));
        encryptDone.store(true);
    });

    int lastPercent = 0;
    while (!encryptDone.load()) {
        uintmax_t outputBytes = safeFileSize(outputPath);
        if (outputBytes > 0 || inputBytes == 0) {
            int percent = calculateEncryptPercent(outputBytes, inputBytes);
            if (percent != lastPercent) {
                printEncryptProgressLine(percent);
                lastPercent = percent;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    worker.join();
    int result = encryptResult.load();
    
    if (result != 0) {
        std::cout << std::endl;
        Output::printError("文件加密失败，错误码: " + std::to_string(result));
        return 1;
    }

    printEncryptProgressLine(100);
    std::cout << std::endl;
    std::cout << std::endl;
    
    Output::printSuccess("加密成功！");
    std::cout << "原文件: " << filePath << std::endl;
    std::cout << "加密文件: " << outputPath << std::endl;
    std::cout << "目标安全域: " << detail->name << std::endl;
    
    return 0;
}

void printHelp() {
    std::cout << "安全域管理命令 (dv domain)" << std::endl;
    std::cout << std::endl;
    std::cout << "操作:" << std::endl;
    std::cout << "  create      创建安全域" << std::endl;
    std::cout << "  list        查看安全域列表" << std::endl;
    std::cout << "  show        查看安全域详情" << std::endl;
    std::cout << "  close       关闭安全域" << std::endl;
    std::cout << "  add-user    添加可见用户" << std::endl;
    std::cout << "  remove-user 移除可见用户" << std::endl;
    std::cout << "  encrypt     加密文件至安全域" << std::endl;
    std::cout << std::endl;
    std::cout << "create 选项:" << std::endl;
    std::cout << "  -n, --name <名称>    安全域名称 (必填)" << std::endl;
    std::cout << "  --payer <承担方>     费用承担方: 创建者/使用者 (必填)" << std::endl;
    std::cout << "  --desc <描述>        安全域描述" << std::endl;
    std::cout << "  --users <用户列表>   可见用户，逗号分隔" << std::endl;
    std::cout << std::endl;
    std::cout << "list 选项:" << std::endl;
    std::cout << "  --status <状态>  按状态筛选: running/closed" << std::endl;
    std::cout << "  --format <格式>  输出格式: table/json" << std::endl;
    std::cout << std::endl;
    std::cout << "show 选项:" << std::endl;
    std::cout << "  --section <部分>  显示部分: info/users/instances/exports/all" << std::endl;
    std::cout << std::endl;
    std::cout << "示例:" << std::endl;
    std::cout << "  dv domain create -n \"研发数据域\" --payer 创建者 --desc \"研发敏感数据\"" << std::endl;
    std::cout << "  dv domain list" << std::endl;
    std::cout << "  dv domain show \"研发数据域\"" << std::endl;
    std::cout << "  dv domain add-user \"研发数据域\" -u user1" << std::endl;
    std::cout << "  dv domain encrypt \"研发数据域\" -f /path/to/file.docx" << std::endl;
}

void printActionHelp(const std::string& action) {
    if (action == "create") {
        std::cout << "创建安全域 (dv domain create)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv domain create [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -n, --name <名称>    安全域名称 (必填)" << std::endl;
        std::cout << "  --payer <承担方>     费用承担方: 创建者/使用者 (必填)" << std::endl;
        std::cout << "  --desc <描述>        安全域描述" << std::endl;
        std::cout << "  --users <用户列表>   可见用户，逗号分隔" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv domain create -n \"研发数据域\" --payer 创建者" << std::endl;
        std::cout << "  dv domain create -n \"财务数据域\" --payer 使用者 --desc \"财务敏感数据\" --users alice,bob" << std::endl;
    } else if (action == "list") {
        std::cout << "查看安全域列表 (dv domain list)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv domain list [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --status <状态>  按状态筛选: running/closed" << std::endl;
        std::cout << "  --format <格式>  输出格式: table/json" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv domain list" << std::endl;
        std::cout << "  dv domain list --status running" << std::endl;
        std::cout << "  dv domain list --format json" << std::endl;
    } else if (action == "show") {
        std::cout << "查看安全域详情 (dv domain show)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv domain show <安全域名称或公钥> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --section <部分>  显示部分: info/users/instances/exports/all (默认: all)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv domain show \"研发数据域\"" << std::endl;
        std::cout << "  dv domain show \"研发数据域\" --section users" << std::endl;
    } else if (action == "close") {
        std::cout << "关闭安全域 (dv domain close)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv domain close <安全域名称或公钥> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  --force  跳过确认提示" << std::endl;
        std::cout << std::endl;
        std::cout << "注意: 关闭安全域后，所有相关实例将被停止，加密文件将无法访问。" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv domain close \"研发数据域\"" << std::endl;
        std::cout << "  dv domain close \"研发数据域\" --force" << std::endl;
    } else if (action == "add-user") {
        std::cout << "添加可见用户 (dv domain add-user)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv domain add-user <安全域名称或公钥> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -u, --user <用户账号>  要添加的用户账号 (必填)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv domain add-user \"研发数据域\" -u alice" << std::endl;
    } else if (action == "remove-user") {
        std::cout << "移除可见用户 (dv domain remove-user)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv domain remove-user <安全域名称或公钥> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -u, --user <用户账号>  要移除的用户账号 (必填)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv domain remove-user \"研发数据域\" -u alice" << std::endl;
    } else if (action == "encrypt") {
        std::cout << "加密文件至安全域 (dv domain encrypt)" << std::endl;
        std::cout << std::endl;
        std::cout << "用法: dv domain encrypt <安全域名称或公钥> [选项]" << std::endl;
        std::cout << std::endl;
        std::cout << "选项:" << std::endl;
        std::cout << "  -f, --file <文件路径>    要加密的文件路径 (必填)" << std::endl;
        std::cout << "  -o, --output <输出路径>  加密后文件的输出路径 (默认: 原文件名.sealed)" << std::endl;
        std::cout << std::endl;
        std::cout << "示例:" << std::endl;
        std::cout << "  dv domain encrypt \"研发数据域\" -f /path/to/file.docx" << std::endl;
        std::cout << "  dv domain encrypt \"研发数据域\" -f data.xlsx -o data_encrypted.sealed" << std::endl;
    } else {
        printHelp();
    }
}

} // namespace DomainCommands
