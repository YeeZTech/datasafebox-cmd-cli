#include "web/api_routes.h"

#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>

#include <httplib.h>

#include "utils/expire_date.h"
#include "utils/utils.h"
#include "web/instance_create_policy.h"
#include "web/json_mapper.h"
#include "web/runtime_guard.h"
#include "web/web_session.h"

#ifndef DV_VERSION
#define DV_VERSION "unknown"
#endif

namespace web {
namespace {

QString Q(const std::string& value) { return QString::fromStdString(value); }

void SetJson(httplib::Response* res, int status, const std::string& body) {
  res->status = status;
  res->set_content(body, "application/json; charset=utf-8");
}

void SetError(httplib::Response* res, int code, const QString& message) {
  SetJson(res, HttpStatusForCode(code), ErrorBody(code, message));
}

// OpResult -> HTTP。成功时回 200 与给定的 body。
void SetOpResult(httplib::Response* res, const bridge::OpResult& result,
                 const QJsonObject& body = QJsonObject()) {
  if (!result.ok) {
    SetError(res, result.code == 0 ? 1 : result.code, result.error);
    return;
  }
  QJsonObject payload = body;
  payload.insert(QStringLiteral("ok"), true);
  SetJson(res, 200, Dump(payload));
}

bool ParseJsonObject(const std::string& raw, QJsonObject* out, QString* error) {
  QJsonParseError parse_error{};
  const QJsonDocument document =
      QJsonDocument::fromJson(QByteArray::fromStdString(raw), &parse_error);
  if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
    *error = QStringLiteral("请求体不是合法 JSON");
    return false;
  }
  *out = document.object();
  return true;
}

// 所有业务端点的统一入口：先过守卫，再执行。守卫失败即返回，绝不带着可疑身份
// 执行任何业务调用。
using Handler = std::function<void(const GuardOutcome&, httplib::Response&)>;

void Guarded(const cli_support::AppContext& ctx, const httplib::Request& req,
             httplib::Response& res, const Handler& handler) {
  const auto cookie =
      SessionSigner::Verify(SessionSigner::ExtractFromHeader(req.get_header_value("Cookie")));
  const GuardOutcome outcome = RuntimeGuard::Prepare(ctx, cookie);
  if (!outcome.ok) {
    SetError(&res, outcome.code, outcome.message);
    return;
  }
  handler(outcome, res);
}

// 查询类结果的统一出口：区分"确实为空"与"查询失败"，后者必须报错而不是回空列表。
void SetQueryResult(httplib::Response* res, const bridge::OpResult& status, const QJsonArray& items,
                    const char* key) {
  if (!status.ok) {
    SetError(res, status.code == 0 ? 1 : status.code, status.error);
    return;
  }
  QJsonObject body;
  body.insert(QLatin1String(key), items);
  SetJson(res, 200, Dump(body));
}

// 新建的排在前面：安全域详情页里"相关安全域实例/应用白名单审核/文件导出审核"
// 三张列表都要按此排序，与桌面端 SecurityDomainDetail.qml 的
// DateTimeUtils.sortByTimeDesc(..., "createdAt") 保持一致。这里统一在拼完
// QJsonObject 之后按 createdAt 字段排——items 本身已经是跨域聚合后的结果，
// 各域各自的原始顺序在聚合后没有意义，只能在这一层统一重排。
void SortByCreatedAtDesc(QJsonArray* items) {
  std::vector<QJsonObject> objects;
  objects.reserve(static_cast<size_t>(items->size()));
  for (const QJsonValue& value : *items) {
    objects.push_back(value.toObject());
  }
  std::stable_sort(objects.begin(), objects.end(), [](const QJsonObject& a, const QJsonObject& b) {
    return a.value(QStringLiteral("createdAt")).toDouble() >
           b.value(QStringLiteral("createdAt")).toDouble();
  });
  QJsonArray sorted;
  for (const QJsonObject& object : objects) {
    sorted.append(object);
  }
  *items = sorted;
}

// 把用户名解析为可见用户记录。CoreLib 的 CreateDomain 要求 auth_user_name 非空，
// 只传 id 会失败，故必须经 casdoor 检索补全（与 dv domain add-user 同一条接口）。
bool ResolveVisibleUser(const cli_support::AppContext& ctx, const bridge::Session& session,
                        const QString& input, dscc::VisibleUserInfo* user, QString* error) {
  const QString trimmed = input.trimmed();
  if (trimmed.isEmpty()) {
    *error = QStringLiteral("用户标识不能为空");
    return false;
  }
  if (!ctx.casdoor.Enabled()) {
    *error = QStringLiteral("Casdoor 服务未配置，无法解析用户: ") + trimmed;
    return false;
  }
  const auto search = ctx.casdoor.SearchUser(session.owner, trimmed, session.access_token);
  if (!search.ok) {
    *error = QStringLiteral("用户搜索失败: ") + search.error;
    return false;
  }
  if (!search.exist || search.auth_user_id.isEmpty()) {
    *error = QStringLiteral("未找到用户: ") + trimmed;
    return false;
  }
  user->account = trimmed;
  user->auth_user_id = search.auth_user_id;
  user->auth_user_name = !search.auth_user_name.isEmpty() ? search.auth_user_name : trimmed;
  user->display_name = !search.display_name.isEmpty() ? search.display_name : user->auth_user_name;
  return true;
}

// 可选 expireDate：日期字符串，与 CLI 的 --expire-date 同一格式与语义（当日
// 23:59:59 前有效），缺省/null = 永久。
//
// 复用 utils::ParseExpireDateToMs 而不是让调用方自己传 epoch 毫秒：网关与 CLI 是
// 同一套授权语义的两个入口，格式一旦分叉，"2026-07-30 是不是包含当天"这种问题就
// 会在两边给出不同答案。
bool ParseExpireDateField(const QJsonObject& body, qint64* out, QString* error) {
  *out = 0;
  const QJsonValue value = body.value(QStringLiteral("expireDate"));
  if (value.isUndefined() || value.isNull()) {
    return true;
  }
  if (!value.isString()) {
    *error = QStringLiteral("expireDate 必须是日期字符串，如 2026-07-30");
    return false;
  }
  int64_t expire_ms = 0;
  std::string parse_error;
  if (!utils::ParseExpireDateToMs(value.toString().toStdString(), &expire_ms, &parse_error)) {
    *error = QString::fromStdString(parse_error);
    return false;
  }
  *out = expire_ms;
  return true;
}

// 数据卷不在本机时挡下启动/加白名单/删除的判定**只**留在守护进程里
// （DvAgentServiceImpl::EnsureInstanceLocal）。这里不再抢先查一遍：网关的每个
// bridge 调用都是一次到 dvagentd 的 gRPC 往返，且要排队等 op_mutex_ 和那条唯一的
// bridge 线程——为了把错误文案换个说法而多走一轮，会让每次点击都慢一拍，
// 而守护进程本来就会带着同样措辞的中文原因驳回（SetOpResult 会把它透传给浏览器）。
// 浏览器侧另有 locality 字段随实例下发，按钮在点之前就已置灰。

// ---- 安全域 ----

void RegisterDomainRoutes(httplib::Server* server, const cli_support::AppContext& ctx) {
  server->Get("/api/domains", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      bridge::OpResult status;
      QList<dscc::DomainInfo> domains = ctx.bridge.ListDomains(&status);
      // 新建的排在前面，同 dv domain list。
      std::sort(domains.begin(), domains.end(),
                [](const dscc::DomainInfo& a, const dscc::DomainInfo& b) {
                  return a.created_at > b.created_at;
                });
      // 归档域默认不展示，与 dv domain list 的 --archived 语义一致。
      const bool include_archived = req.get_param_value("archived") == "true";
      QJsonArray items;
      for (const auto& domain : domains) {
        if (!include_archived && domain.is_archived != 0) {
          continue;
        }
        items.append(ToJson(domain));
      }
      SetQueryResult(&r, status, items, "domains");
    });
  });

  server->Post("/api/domains", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome& guard, httplib::Response& r) {
      QJsonObject body;
      QString error;
      if (!ParseJsonObject(req.body, &body, &error)) {
        SetError(&r, 2, error);
        return;
      }
      dscc::DomainInfo info;
      info.domain_name = body.value(QStringLiteral("name")).toString().trimmed();
      info.remarks = body.value(QStringLiteral("remarks")).toString();
      info.pay_type = body.value(QStringLiteral("payType")).toInt();
      if (info.domain_name.isEmpty()) {
        SetError(&r, 2, QStringLiteral("安全域名称不能为空"));
        return;
      }
      // 与 `dv domain create` 用同一套前置校验。守护进程侧的 CoreLib 无论如何都会
      // 再拦一道（ops::ValidateDomainName），这里做只是为了给出中文的即时反馈，
      // 而不是让浏览器提交一轮才拿回一句英文 Notification。
      std::string validation_error;
      if (!utils::ValidateDomainName(info.domain_name.toStdString(), &validation_error)) {
        SetError(&r, 2, QString::fromStdString(validation_error));
        return;
      }
      if (!utils::ValidateMaxUtf8Length(info.remarks.toStdString(), 500,
                                        "安全域描述不能超过500个字符", &validation_error)) {
        SetError(&r, 2, QString::fromStdString(validation_error));
        return;
      }
      for (const auto value : body.value(QStringLiteral("users")).toArray()) {
        dscc::VisibleUserInfo user;
        if (!ResolveVisibleUser(ctx, guard.session, value.toString(), &user, &error)) {
          SetError(&r, 2, error);
          return;
        }
        info.visible_users.append(user);
      }

      QString domain_code;
      const bridge::OpResult result = ctx.bridge.CreateDomain(info, &domain_code);
      QJsonObject created;
      created.insert(QStringLiteral("domainCode"), domain_code);
      SetOpResult(&r, result, created);
    });
  });

  server->Get(R"(/api/domains/([^/]+))",
              [ctx](const httplib::Request& req, httplib::Response& res) {
                Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
                  const auto domain = ctx.bridge.DetailDomain(Q(req.matches[1]));
                  if (!domain.has_value()) {
                    SetError(&r, 5, QStringLiteral("未找到安全域: ") + Q(req.matches[1]));
                    return;
                  }
                  SetJson(&r, 200, Dump(ToJson(*domain)));
                });
              });

  server->Patch(
      R"(/api/domains/([^/]+))", [ctx](const httplib::Request& req, httplib::Response& res) {
        Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
          QJsonObject body;
          QString error;
          if (!ParseJsonObject(req.body, &body, &error)) {
            SetError(&r, 2, error);
            return;
          }
          const QString remarks = body.value(QStringLiteral("remarks")).toString();
          std::string validation_error;
          if (!utils::ValidateMaxUtf8Length(remarks.toStdString(), 500,
                                            "安全域描述不能超过500个字符", &validation_error)) {
            SetError(&r, 2, QString::fromStdString(validation_error));
            return;
          }
          SetOpResult(&r, ctx.bridge.UpdateDomainDesc(Q(req.matches[1]), remarks));
        });
      });

  server->Delete(R"(/api/domains/([^/]+))",
                 [ctx](const httplib::Request& req, httplib::Response& res) {
                   Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
                     SetOpResult(&r, ctx.bridge.DeleteDomain(Q(req.matches[1])));
                   });
                 });

  server->Post(R"(/api/domains/([^/]+)/close)",
               [ctx](const httplib::Request& req, httplib::Response& res) {
                 Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
                   SetOpResult(&r, ctx.bridge.CloseDomain(Q(req.matches[1])));
                 });
               });

  server->Post(R"(/api/domains/([^/]+)/archive)",
               [ctx](const httplib::Request& req, httplib::Response& res) {
                 Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
                   SetOpResult(&r, ctx.bridge.ArchiveDomain(Q(req.matches[1])));
                 });
               });

  server->Post(R"(/api/domains/([^/]+)/unarchive)",
               [ctx](const httplib::Request& req, httplib::Response& res) {
                 Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
                   SetOpResult(&r, ctx.bridge.UnarchiveDomain(Q(req.matches[1])));
                 });
               });

  server->Post(
      R"(/api/domains/([^/]+)/users)", [ctx](const httplib::Request& req, httplib::Response& res) {
        Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome& guard, httplib::Response& r) {
          QJsonObject body;
          QString error;
          if (!ParseJsonObject(req.body, &body, &error)) {
            SetError(&r, 2, error);
            return;
          }
          // 前端传的是用户名；先解析成 auth_user_id 再交给守护进程。
          dscc::VisibleUserInfo user;
          if (!ResolveVisibleUser(ctx, guard.session, body.value(QStringLiteral("user")).toString(),
                                  &user, &error)) {
            SetError(&r, 2, error);
            return;
          }
          SetOpResult(&r, ctx.bridge.AddUserToDomain(Q(req.matches[1]), user.auth_user_id));
        });
      });

  server->Delete(R"(/api/domains/([^/]+)/users/([^/]+))", [ctx](const httplib::Request& req,
                                                                httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      SetOpResult(&r, ctx.bridge.RemoveUserFromDomain(Q(req.matches[1]), Q(req.matches[2])));
    });
  });
}

// ---- 实例 ----

// 解析 Web API 的细粒度白名单输入，并交由守护进程（dvagentd）完成路径解析与自动
// 内容锁定探测：dvwebd 以非 root + ProtectHome/PrivateTmp 运行，无法可靠读取宿主
// /root 或 /tmp 下的脚本文件，必须由守护进程在宿主文件视图下统一判定。
bool ParseIndexArrayField(const QJsonObject& body, const QString& field_name, std::vector<int>* out,
                          QString* error) {
  if (!body.contains(field_name) || body.value(field_name).isNull()) {
    return true;
  }
  const QJsonValue raw = body.value(field_name);
  if (!raw.isArray()) {
    *error = field_name + QStringLiteral(" 必须为整数数组");
    return false;
  }
  for (const QJsonValue& value : raw.toArray()) {
    if (!value.isDouble()) {
      *error = field_name + QStringLiteral(" 中的元素必须是整数");
      return false;
    }
    const double number = value.toDouble();
    if (!std::isfinite(number) || std::floor(number) != number ||
        number < static_cast<double>(std::numeric_limits<int>::min()) ||
        number > static_cast<double>(std::numeric_limits<int>::max())) {
      *error = field_name + QStringLiteral(" 中的元素必须是整数");
      return false;
    }
    out->push_back(static_cast<int>(number));
  }
  return true;
}

bool ParseMatchModeField(const QJsonObject& body, const QString& field_name, bool* allow_extra_args,
                         QString* error) {
  *allow_extra_args = false;
  if (!body.contains(field_name) || body.value(field_name).isNull()) {
    return true;
  }
  const QJsonValue raw = body.value(field_name);
  if (!raw.isString()) {
    *error = field_name + QStringLiteral(" 仅支持 exact 或 prefix");
    return false;
  }
  const QString mode = raw.toString().trimmed();
  if (mode.isEmpty() || mode == QStringLiteral("exact")) {
    *allow_extra_args = false;
    return true;
  }
  if (mode == QStringLiteral("prefix")) {
    *allow_extra_args = true;
    return true;
  }
  *error = field_name + QStringLiteral(" 仅支持 exact 或 prefix，收到: ") + mode;
  return false;
}

bool ParseAndResolveWebArgvWhitelist(const cli_support::AppContext& ctx, const QJsonObject& body,
                                     const QString& argv_field, const QString& match_mode_field,
                                     const QString& arg_files_field,
                                     const QString& no_arg_files_field,
                                     const QString& exec_path_override,
                                     dscc::ArgvWhitelistSpec* spec_out, QString* exec_path_out,
                                     int* error_code, QString* error_message) {
  const QJsonValue raw_argv = body.value(argv_field);
  if (!raw_argv.isArray()) {
    *error_code = 2;
    *error_message = argv_field + QStringLiteral(" 必须为字符串数组");
    return false;
  }
  bridge::DsccBridge::ArgvWhitelistResolveInput resolve_input;
  for (const QJsonValue& value : raw_argv.toArray()) {
    if (!value.isString()) {
      *error_code = 2;
      *error_message = argv_field + QStringLiteral(" 中的每一项都必须是字符串");
      return false;
    }
    resolve_input.argv.push_back(value.toString().toStdString());
  }
  QString parse_error;
  if (!ParseMatchModeField(body, match_mode_field, &resolve_input.allow_extra_args, &parse_error) ||
      !ParseIndexArrayField(body, arg_files_field, &resolve_input.file_indexes, &parse_error) ||
      !ParseIndexArrayField(body, no_arg_files_field, &resolve_input.no_file_indexes,
                            &parse_error)) {
    *error_code = 2;
    *error_message = parse_error;
    return false;
  }
  resolve_input.exec_path_override = exec_path_override.toStdString();

  bridge::OpResult resolve_status;
  const auto resolved = ctx.bridge.ResolveArgvWhitelist(resolve_input, &resolve_status);
  if (!resolved.has_value()) {
    *error_code = resolve_status.code == 0 ? 2 : resolve_status.code;
    *error_message = resolve_status.error;
    return false;
  }
  *spec_out = resolved->spec;
  *exec_path_out = QString::fromStdString(resolved->exec_path);
  return true;
}

void RegisterInstanceRoutes(httplib::Server* server, const cli_support::AppContext& ctx) {
  server->Get("/api/instances", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome& guard, httplib::Response& r) {
      const QString domain_filter = Q(req.get_param_value("domain")).trimmed();
      bridge::OpResult status;

      // 指定安全域：原样查该域，不按创建者过滤——安全域详情页的"相关安全域实例"
      // 要看到别人提交的实例申请才能审核。
      if (!domain_filter.isEmpty()) {
        auto instances = ctx.bridge.ListInstances(domain_filter, &status);
        // 新建的排在前面，同下面的聚合分支、同 dv instance list。
        std::sort(instances.begin(), instances.end(),
                  [](const dscc::InstanceInfo& a, const dscc::InstanceInfo& b) {
                    return a.created_at > b.created_at;
                  });
        SetQueryResult(&r, status, ToJsonArray(instances), "instances");
        return;
      }

      // 不给 domain 时聚合"全部安全域下本人创建的实例"，语义同 dv instance list。
      //
      // 不能把空串透传给 ListInstances——SDK 侧是 domain_code 的精确匹配，本地库里
      // 每条实例都挂在某个域下，空串永远匹配不到任何一行，侧边栏的实例下拉会恒为空。
      // 同 /api/audits 不给 domain 时的处理，逐域查询后合并。
      const QList<dscc::DomainInfo> domains = ctx.bridge.ListDomains(&status);
      if (!status.ok) {
        SetError(&r, status.code == 0 ? 1 : status.code, status.error);
        return;
      }
      QList<dscc::InstanceInfo> instances;
      for (const dscc::DomainInfo& domain : domains) {
        for (const dscc::InstanceInfo& instance :
             ctx.bridge.ListInstances(domain.domain_code, &status)) {
          // 与 dv instance list 一致：默认只列当前账号创建的实例。
          // can_manage 由守护进程用 dscc::ops::IsInstanceManager 算好下发，
          // 不在这里重新比一遍 creator_user_id——三端口径必须一致。
          if (instance.can_manage) {
            instances.append(instance);
          }
        }
        if (!status.ok) {
          SetError(&r, status.code == 0 ? 1 : status.code, status.error);
          return;
        }
      }
      // 新建的排在前面，同 dv instance list。
      std::sort(instances.begin(), instances.end(),
                [](const dscc::InstanceInfo& a, const dscc::InstanceInfo& b) {
                  return a.created_at > b.created_at;
                });
      SetQueryResult(&r, status, ToJsonArray(instances), "instances");
    });
  });

  server->Post("/api/instances", [ctx](const httplib::Request& req, httplib::Response& res) {
    QJsonObject body;
    QString error;
    if (!ParseJsonObject(req.body, &body, &error)) {
      SetError(&res, 2, error);
      return;
    }
    // Enforce device-only creation before any bridge/session preparation.
    if (!IsDeviceOnlyInstanceCreate(body)) {
      SetError(&res, 2,
               QStringLiteral("Web 仅支持加密磁盘实例；目录模式请使用 dv instance create --path"));
      return;
    }
    Guarded(ctx, req, res, [&ctx, &req, &body, &error](const GuardOutcome&, httplib::Response& r) {
      dscc::InstanceInfo info;
      info.domain_code = body.value(QStringLiteral("domainCode")).toString().trimmed();
      info.instance_name = body.value(QStringLiteral("instanceName")).toString().trimmed();
      info.disk_partition = body.value(QStringLiteral("diskPartition")).toString().trimmed();
      if (info.domain_code.isEmpty() || info.instance_name.isEmpty() ||
          info.disk_partition.isEmpty()) {
        SetError(&r, 2, QStringLiteral("domainCode / instanceName / diskPartition 均为必填"));
        return;
      }
      QString whitelist = body.value(QStringLiteral("whitelistPath")).toString().trimmed();
      // 随实例下发的白名单同样可以被钉在一条命令行上，由守护进程统一解析与校验。
      dscc::ArgvWhitelistSpec whitelist_argv_spec;
      if (body.contains(QStringLiteral("whitelistArgv")) &&
          !body.value(QStringLiteral("whitelistArgv")).isNull()) {
        int err_code = 2;
        QString err_msg;
        if (!ParseAndResolveWebArgvWhitelist(
                ctx, body, QStringLiteral("whitelistArgv"), QStringLiteral("whitelistMatchMode"),
                QStringLiteral("whitelistArgFileIndexes"),
                QStringLiteral("whitelistNoArgFileIndexes"), whitelist, &whitelist_argv_spec,
                &whitelist, &err_code, &err_msg)) {
          SetError(&r, err_code, err_msg);
          return;
        }
      }
      // 与 CLI 的非交互分支同一条规矩：网关没法弹确认框，就不替调用方默默接受一个
      // 它没看到的默认期限，而是要求显式给出。
      if (!body.contains(QStringLiteral("expireDate")) ||
          body.value(QStringLiteral("expireDate")).isNull()) {
        SetError(&r, 2, QStringLiteral("expireDate 为必填，如 2026-07-30"));
        return;
      }
      qint64 expire_date_ms = 0;
      if (!ParseExpireDateField(body, &expire_date_ms, &error)) {
        SetError(&r, 2, error);
        return;
      }

      // 与 `dv instance create` 同一份去重判定：上一次创建失败留下的 TMP_I 记录
      // 只在本地，不拦的话每重试一次就再攒一条。
      const auto conflict = bridge::FindCreateFailedConflict(
          ctx.bridge.ListInstances(info.domain_code), info.instance_name, info.disk_partition);
      if (conflict.has_value()) {
        const bool same_name = conflict->instance_name.trimmed() == info.instance_name;
        SetError(&r, same_name ? 6 : 7,
                 (same_name ? QStringLiteral("该安全域下已有同名且创建失败的实例 %1，请先删除它")
                            : QStringLiteral("该磁盘分区上已有创建失败的实例 %1，请先删除它"))
                     .arg(conflict->instance_code));
        return;
      }

      QString instance_code;
      const bridge::OpResult result = ctx.bridge.CreateInstance(
          info, whitelist, expire_date_ms, whitelist_argv_spec, &instance_code);
      QJsonObject created;
      created.insert(QStringLiteral("instanceCode"), instance_code);
      SetOpResult(&r, result, created);
    });
  });

  server->Get(R"(/api/instances/([^/]+))",
              [ctx](const httplib::Request& req, httplib::Response& res) {
                Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
                  const auto instance = ctx.bridge.DetailInstance(Q(req.matches[1]));
                  if (!instance.has_value()) {
                    SetError(&r, 5, QStringLiteral("未找到实例: ") + Q(req.matches[1]));
                    return;
                  }
                  SetJson(&r, 200, Dump(ToJson(*instance)));
                });
              });

  // 启动/删除的本机可用性判定在守护进程侧（见本文件上方注释）：那里能直接读到
  // 实例记录，不必为此再走一次 gRPC 往返。
  server->Post(R"(/api/instances/([^/]+)/start)",
               [ctx](const httplib::Request& req, httplib::Response& res) {
                 Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
                   SetOpResult(&r, ctx.bridge.StartInstance(Q(req.matches[1])));
                 });
               });

  server->Delete(R"(/api/instances/([^/]+))",
                 [ctx](const httplib::Request& req, httplib::Response& res) {
                   Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
                     SetOpResult(&r, ctx.bridge.DeleteInstance(Q(req.matches[1])));
                   });
                 });

  server->Post(R"(/api/instances/([^/]+)/whitelist)", [ctx](const httplib::Request& req,
                                                            httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      QJsonObject body;
      QString error;
      if (!ParseJsonObject(req.body, &body, &error)) {
        SetError(&r, 2, error);
        return;
      }
      QString path = body.value(QStringLiteral("path")).toString().trimmed();
      // argv 给出时按命令行授权（细粒度），否则沿用只按可执行文件路径授权的老
      // 语义。交由守护进程解析，确保与 CLI 共享同一宿主文件视图与校验规则。
      dscc::ArgvWhitelistSpec argv_spec;
      if (body.contains(QStringLiteral("argv")) && !body.value(QStringLiteral("argv")).isNull()) {
        int err_code = 2;
        QString err_msg;
        if (!ParseAndResolveWebArgvWhitelist(
                ctx, body, QStringLiteral("argv"), QStringLiteral("matchMode"),
                QStringLiteral("argFileIndexes"), QStringLiteral("noArgFileIndexes"), path,
                &argv_spec, &path, &err_code, &err_msg)) {
          SetError(&r, err_code, err_msg);
          return;
        }
      }
      if (path.isEmpty()) {
        SetError(&r, 2, QStringLiteral("path 不能为空（或用 argv 给出完整命令行）"));
        return;
      }
      qint64 expire_date_ms = 0;
      if (!ParseExpireDateField(body, &expire_date_ms, &error)) {
        SetError(&r, 2, error);
        return;
      }
      // 白名单最终要落到该实例的内核域上，而内核域是挂载时才建立的；盘不在本机时
      // 提交只会往后端记一条永远进不了内核的申请——这一判定同样由守护进程负责。
      SetOpResult(&r, ctx.bridge.AddWhitelistToInstance(Q(req.matches[1]), path, expire_date_ms,
                                                        argv_spec));
    });
  });

  server->Delete(R"(/api/instances/([^/]+)/whitelist/([^/]+))", [ctx](const httplib::Request& req,
                                                                      httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      SetOpResult(&r, ctx.bridge.RemoveWhitelistFromInstance(Q(req.matches[1]), Q(req.matches[2])));
    });
  });

  server->Post(R"(/api/instances/([^/]+)/export)", [ctx](const httplib::Request& req,
                                                         httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      QJsonObject body;
      QString error;
      if (!ParseJsonObject(req.body, &body, &error)) {
        SetError(&r, 2, error);
        return;
      }
      // 接受 path（单个）或 paths（数组），与 `dv instance export -f a,b,c` 的
      // 逗号分隔列表对齐。保留 path 是为了不破坏既有调用方。
      QStringList paths;
      const QJsonValue multi = body.value(QStringLiteral("paths"));
      if (multi.isArray()) {
        for (const QJsonValue& value : multi.toArray()) {
          const QString path = value.toString().trimmed();
          if (!path.isEmpty()) {
            paths.append(path);
          }
        }
      } else {
        const QString path = body.value(QStringLiteral("path")).toString().trimmed();
        if (!path.isEmpty()) {
          paths.append(path);
        }
      }
      if (paths.isEmpty()) {
        SetError(&r, 2, QStringLiteral("path / paths 不能为空"));
        return;
      }
      // 导出申请没有时限概念（后端对 applyType=2 不存截止时刻），显式拒绝而不是静默
      // 忽略，免得调用方以为拿到的是一份限时导出权限。
      if (body.contains(QStringLiteral("expireDate")) ||
          body.contains(QStringLiteral("ttlSeconds"))) {
        SetError(&r, 2, QStringLiteral("导出申请没有时限，审核通过后永久有效，请移除 expireDate"));
        return;
      }
      QString reason;
      const QJsonValue reason_val = body.contains(QStringLiteral("reason"))
                                        ? body.value(QStringLiteral("reason"))
                                        : body.value(QStringLiteral("applyReason"));
      if (!reason_val.isUndefined() && !reason_val.isNull()) {
        if (!reason_val.isString()) {
          SetError(&r, 2, QStringLiteral("reason 必须是字符串"));
          return;
        }
        reason = reason_val.toString().trimmed();
        std::string reason_err;
        if (!utils::ValidateMaxUtf8Length(reason.toStdString(), 500, "申请原因不能超过500个字符",
                                          &reason_err)) {
          SetError(&r, 2, Q(reason_err));
          return;
        }
      }
      // 逐个提交：SDK 的 ExportFileFromInstance 一次只受理一个文件。任一失败即整体
      // 报错并中止——继续提交剩余文件只会得到一份用户没法解释的"部分成功"。
      for (const QString& path : paths) {
        const bridge::OpResult result =
            ctx.bridge.ExportFileFromInstance(Q(req.matches[1]), path, reason);
        if (!result.ok) {
          SetError(
              &r, result.code == 0 ? 1 : result.code,
              paths.size() > 1 ? QStringLiteral("%1（%2）").arg(result.error, path) : result.error);
          return;
        }
      }
      QJsonObject ok;
      ok.insert(QStringLiteral("ok"), true);
      ok.insert(QStringLiteral("count"), paths.size());
      SetJson(&r, 200, Dump(ok));
    });
  });
}

// ---- 审核 ----

// 审批前的权限与状态校验：仅允许安全域创建者（domain.can_manage）在安全域
// 未停用时执行审批；不通过时写入错误响应并返回 false。
bool EnsureCanAudit(httplib::Response* res, const dscc::DomainInfo& domain,
                    const QString& action_text) {
  if (!domain.can_manage) {
    SetError(res, 4, QStringLiteral("仅安全域创建者可") + action_text);
    return false;
  }
  if (bridge::IsDomainInactive(domain)) {
    SetError(res, 7,
             QStringLiteral("安全域 \"%1\" 处于%2状态，无法%3")
                 .arg(domain.domain_name, bridge::DomainStatusText(domain), action_text));
    return false;
  }
  return true;
}

struct AuditTarget {
  dscc::AuditInfo audit;
  dscc::DomainInfo domain;
  uint32_t apply_type = 0;
};

// 按申请编号（给了文件编号就再按文件编号）定位审核记录及其所属安全域。
// POST /api/audits/{applyCode} 不带类型也不带域，只能逐域、逐类型找。这里故意
// 在全部安全域里找而不是只找本人创建的：找到了却无权审，要回 403 而不是 404。
std::optional<AuditTarget> FindAuditTarget(const cli_support::AppContext& ctx,
                                           const QString& apply_code, const QString& file_code,
                                           bridge::OpResult* status) {
  for (const dscc::DomainInfo& domain : ctx.bridge.ListDomains(status)) {
    if (bridge::IsDomainCreateFailed(domain)) {
      continue;
    }
    for (const uint32_t apply_type : {bridge::kApplyTypeWhitelist, bridge::kApplyTypeExport}) {
      for (const dscc::AuditInfo& audit :
           ctx.bridge.ListAudits(domain.domain_code, apply_type, status)) {
        if (audit.apply_code == apply_code &&
            (file_code.isEmpty() || audit.file_code == file_code)) {
          return AuditTarget{audit, domain, apply_type};
        }
      }
      if (!status->ok) {
        return std::nullopt;
      }
    }
  }
  return std::nullopt;
}

// 实例所属的安全域。走列表而不是 DetailDomain：详情会在守护进程里同步查一次
// SSO，这里只需要 can_manage 与状态，本地缓存就有。
std::optional<dscc::DomainInfo> FindDomain(const cli_support::AppContext& ctx,
                                           const QString& domain_code, bridge::OpResult* status) {
  for (const dscc::DomainInfo& domain : ctx.bridge.ListDomains(status)) {
    if (domain.domain_code == domain_code) {
      return domain;
    }
  }
  return std::nullopt;
}

void RegisterAuditRoutes(httplib::Server* server, const cli_support::AppContext& ctx) {
  server->Get("/api/audits", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome& guard, httplib::Response& r) {
      const QString type = Q(req.get_param_value("type"));
      const QString domain_filter = Q(req.get_param_value("domain")).trimmed();
      const bool pending_only = req.get_param_value("status") == "pending";

      // 待审核的安全域集合：不给 domain 时聚合"本人创建的全部安全域"。
      //
      // 不能直接把空串透传给 ListAudits——SDK 侧是 `domain_code == ""` 的精确匹配
      // （dscc/core/net/api/audit_list_api.cpp），永远匹配不到任何一行，全局审核页
      // 会恒为空。dv audit list 本来就是逐域查询后再合并的，这里照做。
      QList<dscc::DomainInfo> domains;
      bridge::OpResult status;
      if (domain_filter.isEmpty()) {
        for (const dscc::DomainInfo& domain : ctx.bridge.ListDomains(&status)) {
          if (bridge::IsDomainCreateFailed(domain)) {
            continue;
          }
          // 审核是创建者的权限，非创建者查了也审不了。同上，用下发的 can_manage。
          if (domain.can_manage) {
            domains.append(domain);
          }
        }
        if (!status.ok) {
          SetError(&r, status.code == 0 ? 1 : status.code, status.error);
          return;
        }
      } else {
        const auto detail = ctx.bridge.DetailDomain(domain_filter);
        if (!detail.has_value()) {
          SetError(&r, 5, QStringLiteral("未找到安全域: ") + domain_filter);
          return;
        }
        domains.append(*detail);
      }

      QJsonArray items;

      // 实例化申请：dscc 没有把它归进 ListAudits，得从各域的实例列表里挑出待审的。
      // 归一化成与白名单/导出同形状的条目，让前端只维护一张表。
      if (type == QStringLiteral("instance")) {
        for (const dscc::DomainInfo& domain : domains) {
          const auto instances = ctx.bridge.ListInstances(domain.domain_code, &status);
          if (!status.ok) {
            SetError(&r, status.code == 0 ? 1 : status.code, status.error);
            return;
          }
          for (const dscc::InstanceInfo& instance : instances) {
            // 创建失败的实例状态码同样是 0，但它从没到过后端，不是一条能审的申请。
            // 同上面对创建失败安全域的过滤、同 dv audit list。
            if (bridge::IsInstanceCreateFailed(instance)) {
              continue;
            }
            if (pending_only && instance.instance_status != bridge::kInstanceStatusPending) {
              continue;
            }
            QJsonObject object;
            object.insert(QStringLiteral("kind"), QStringLiteral("instance"));
            // applyCode 用实例编号：审核动作走 POST /api/audits/instance/{instanceCode}。
            object.insert(QStringLiteral("applyCode"), instance.instance_code);
            object.insert(QStringLiteral("instanceCode"), instance.instance_code);
            object.insert(QStringLiteral("fileName"), instance.instance_name);
            object.insert(QStringLiteral("applicantUserId"), instance.creator_user_id);
            object.insert(QStringLiteral("status"), static_cast<int>(instance.instance_status));
            object.insert(QStringLiteral("statusText"), bridge::InstanceStatusText(instance));
            object.insert(QStringLiteral("expireAt"), static_cast<qint64>(instance.expire_at));
            object.insert(QStringLiteral("createdAt"), static_cast<qint64>(instance.created_at));
            object.insert(QStringLiteral("createdAtText"),
                          bridge::FormatTimestamp(instance.created_at));
            object.insert(QStringLiteral("domainCode"), domain.domain_code);
            object.insert(QStringLiteral("domainName"), domain.domain_name);
            items.append(object);
          }
        }
        // 新建的排在前面，同 dv audit list 与安全域详情页里的相关实例列表。
        SortByCreatedAtDesc(&items);
        QJsonObject body;
        body.insert(QLatin1String("audits"), items);
        SetJson(&r, 200, Dump(body));
        return;
      }

      // 与 dv audit list --type 一致：whitelist=1、export=2。
      const uint32_t apply_type =
          type == QStringLiteral("export") ? bridge::kApplyTypeExport : bridge::kApplyTypeWhitelist;
      for (const dscc::DomainInfo& domain : domains) {
        const auto audits = ctx.bridge.ListAudits(domain.domain_code, apply_type, &status);
        if (!status.ok) {
          SetError(&r, status.code == 0 ? 1 : status.code, status.error);
          return;
        }
        for (const dscc::AuditInfo& audit : audits) {
          if (pending_only && audit.status != bridge::kAuditStatusPending) {
            continue;
          }
          QJsonObject object = ToJson(audit);
          object.insert(QStringLiteral("kind"), type == QStringLiteral("export")
                                                    ? QStringLiteral("export")
                                                    : QStringLiteral("whitelist"));
          // dscc::AuditInfo 不带域字段，而跨域聚合后前端必须能说清"这条是哪个域的"。
          object.insert(QStringLiteral("domainCode"), domain.domain_code);
          object.insert(QStringLiteral("domainName"), domain.domain_name);
          items.append(object);
        }
      }
      // 新建的排在前面，同 dv audit list 与桌面端 SecurityDomainDetail.qml。
      SortByCreatedAtDesc(&items);
      QJsonObject body;
      body.insert(QLatin1String("audits"), items);
      SetJson(&r, 200, Dump(body));
    });
  });

  server->Post(
      R"(/api/audits/([^/]+))", [ctx](const httplib::Request& req, httplib::Response& res) {
        Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
          QJsonObject body;
          QString error;
          if (!ParseJsonObject(req.body, &body, &error)) {
            SetError(&r, 2, error);
            return;
          }
          // approved 必须显式给出：审批是不可逆动作，缺省成"通过"极其危险。
          if (!body.contains(QStringLiteral("approved"))) {
            SetError(&r, 2, QStringLiteral("必须显式提供 approved"));
            return;
          }
          const QString apply_code = Q(req.matches[1]);
          const QString file_code = body.value(QStringLiteral("fileCode")).toString();
          bridge::OpResult status;
          const auto target = FindAuditTarget(ctx, apply_code, file_code, &status);
          if (!status.ok) {
            SetError(&r, status.code == 0 ? 1 : status.code, status.error);
            return;
          }
          if (!target.has_value()) {
            SetError(&r, 5, QStringLiteral("未找到审核申请: ") + apply_code);
            return;
          }
          const QString kind = target->apply_type == bridge::kApplyTypeExport
                                   ? QStringLiteral("文件导出申请")
                                   : QStringLiteral("应用白名单申请");
          if (!EnsureCanAudit(&r, target->domain, QStringLiteral("审核") + kind)) {
            return;
          }
          if (target->audit.status != bridge::kAuditStatusPending) {
            SetError(&r, 7,
                     QStringLiteral("%1 \"%2\" 状态为 \"%3\"，无法审核")
                         .arg(kind, apply_code, bridge::AuditStatusText(target->audit.status)));
            return;
          }
          SetOpResult(&r, ctx.bridge.AuditRequest(apply_code, file_code,
                                                  body.value(QStringLiteral("approved")).toBool(),
                                                  body.value(QStringLiteral("reason")).toString()));
        });
      });

  server->Post(R"(/api/audits/instance/([^/]+))", [ctx](const httplib::Request& req,
                                                        httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      QJsonObject body;
      QString error;
      if (!ParseJsonObject(req.body, &body, &error)) {
        SetError(&r, 2, error);
        return;
      }
      if (!body.contains(QStringLiteral("approved"))) {
        SetError(&r, 2, QStringLiteral("必须显式提供 approved"));
        return;
      }
      const QString instance_code = Q(req.matches[1]);
      const auto instance = ctx.bridge.DetailInstance(instance_code);
      if (!instance.has_value()) {
        SetError(&r, 5, QStringLiteral("未找到实例: ") + instance_code);
        return;
      }
      bridge::OpResult status;
      const auto domain = FindDomain(ctx, instance->domain_code, &status);
      if (!status.ok) {
        SetError(&r, status.code == 0 ? 1 : status.code, status.error);
        return;
      }
      if (!domain.has_value()) {
        SetError(&r, 5, QStringLiteral("未找到实例所属安全域: ") + instance->domain_code);
        return;
      }
      if (!EnsureCanAudit(&r, *domain, QStringLiteral("审核实例化申请"))) {
        return;
      }
      // 创建失败或非待审核状态的实例不可审核，与 `dv audit instance` 保持一致。
      if (bridge::IsInstanceCreateFailed(*instance)) {
        SetError(
            &r, 7,
            QStringLiteral("实例 \"%1\" 处于创建失败状态，无法审核").arg(instance->instance_name));
        return;
      }
      if (instance->instance_status != bridge::kInstanceStatusPending) {
        SetError(&r, 7,
                 QStringLiteral("实例 \"%1\" 状态为 \"%2\"，无法审核")
                     .arg(instance->instance_name, bridge::InstanceStatusText(*instance)));
        return;
      }
      SetOpResult(&r, ctx.bridge.AuditInstanceRequest(
                          instance_code, body.value(QStringLiteral("approved")).toBool()));
    });
  });
}

// ---- 消息 / 用户 ----

void RegisterMessageRoutes(httplib::Server* server, const cli_support::AppContext& ctx) {
  server->Get("/api/messages", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx](const GuardOutcome&, httplib::Response& r) {
      bridge::OpResult status;
      auto messages = ctx.bridge.ListMessages(&status);
      // 核心库按 id 升序返回（旧消息在前),这里按时间倒序重排，
      // 与 CLI 端 message_commands::SortedMessages、桌面端 DsccBridge::loadMessageList 保持一致，
      // 使前端分页第一页显示最新消息。
      std::sort(messages.begin(), messages.end(),
                [](const dscc::MessageInfo& a, const dscc::MessageInfo& b) {
                  const uint64_t ta = a.created_at > 0 ? a.created_at : a.time;
                  const uint64_t tb = b.created_at > 0 ? b.created_at : b.time;
                  return ta > tb;
                });
      SetQueryResult(&r, status, ToJsonArray(messages), "messages");
    });
  });

  server->Post("/api/messages/read-all",
               [ctx](const httplib::Request& req, httplib::Response& res) {
                 Guarded(ctx, req, res, [&ctx](const GuardOutcome&, httplib::Response& r) {
                   SetOpResult(&r, ctx.bridge.ReadAllMessages());
                 });
               });

  server->Post(R"(/api/messages/([^/]+)/read)",
               [ctx](const httplib::Request& req, httplib::Response& res) {
                 Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
                   SetOpResult(&r, ctx.bridge.ReadMessage(Q(req.matches[1])));
                 });
               });

  server->Delete(R"(/api/messages/([^/]+))",
                 [ctx](const httplib::Request& req, httplib::Response& res) {
                   Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
                     SetOpResult(&r, ctx.bridge.DeleteMessage(Q(req.matches[1])));
                   });
                 });

  // 不落地任何变更的账号校验：供"添加可见用户"类弹窗在真正提交前就核实账号是否
  // 存在，复用与 POST /api/domains、POST /api/domains/:code/users 相同的
  // ResolveVisibleUser/Casdoor 校验，保证三处报错一致。必须注册在
  // /api/users/([^/]+) 之前——httplib 按注册顺序匹配正则，"resolve" 否则会被
  // 那条通配路由当成 authUserId 吃掉。
  server->Get("/api/users/resolve", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome& guard, httplib::Response& r) {
      dscc::VisibleUserInfo user;
      QString error;
      if (!ResolveVisibleUser(ctx, guard.session, Q(req.get_param_value("account")), &user,
                              &error)) {
        SetError(&r, 2, error);
        return;
      }
      SetJson(&r, 200, Dump(ToJson(user)));
    });
  });

  server->Get(R"(/api/users/([^/]+))", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      const auto user = ctx.bridge.DetailVisibleUser(Q(req.matches[1]));
      if (!user.has_value()) {
        SetError(&r, 5, QStringLiteral("未找到用户: ") + Q(req.matches[1]));
        return;
      }
      SetJson(&r, 200, Dump(ToJson(*user)));
    });
  });
}

// ---- 服务端文件浏览 ----
// Web 端"选择文件"选的是守护进程所在主机上的文件：浏览器的 <input type=file> 只
// 拿得到文件名，而加密/导入/白名单全部按绝对路径工作。列目录由守护进程执行——
// 本进程以 dvweb 用户 + ProtectSystem=strict 运行，看到的文件树并不完整。

void RegisterFsRoutes(httplib::Server* server, const cli_support::AppContext& ctx) {
  server->Get("/api/fs/list", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      bridge::OpResult status;
      const auto listing = ctx.bridge.ListDirectory(
          Q(req.get_param_value("path")), req.get_param_value("hidden") == "1",
          req.get_param_value("dirsOnly") == "1", Q(req.get_param_value("filter")), &status);
      if (!listing.has_value()) {
        SetError(&r, status.code == 0 ? 1 : status.code, status.error);
        return;
      }
      QJsonObject body;
      body.insert(QStringLiteral("path"), listing->path);
      body.insert(QStringLiteral("parent"), listing->parent);
      body.insert(QStringLiteral("truncated"), listing->truncated);
      body.insert(QStringLiteral("entries"), ToJsonArray(listing->entries));
      SetJson(&r, 200, Dump(body));
    });
  });

  server->Get("/api/fs/disks", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx](const GuardOutcome&, httplib::Response& r) {
      bridge::OpResult status;
      const auto devices = ctx.bridge.ListBlockDevices(&status);
      SetQueryResult(&r, status, ToJsonArray(devices), "devices");
    });
  });
}

// ---- 本地操作记录与进行中的传输 ----
// 流水是 CoreLib 里 domain.db 的两张表（dscc/core/db/table/record_ops.h），由守护
// 进程读写：本进程以 dvweb 用户 + ProtectSystem=strict 运行，既进不去数据根，也
// 不链接 CoreLib。写入点（加密收尾、传输收尾）本来就在守护进程侧。

void RegisterRecordRoutes(httplib::Server* server, const cli_support::AppContext& ctx) {
  // 进行中的传输。注册在 /api/transfers/([^/]+)/... 之前——cpp-httplib 按注册顺序
  // 匹配，否则 "active" 会被当成 transfer_id 吃掉。
  server->Get("/api/transfers/active", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx](const GuardOutcome&, httplib::Response& r) {
      bridge::OpResult status;
      const auto transfers = ctx.bridge.ListActiveTransfers(&status);
      SetQueryResult(&r, status, ToJsonArray(transfers), "transfers");
    });
  });

  server->Get("/api/records/encrypt", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      bridge::OpResult status;
      const int limit =
          req.has_param("limit") ? std::atoi(req.get_param_value("limit").c_str()) : 0;
      const auto records =
          ctx.bridge.ListEncryptRecords(Q(req.get_param_value("domain")), limit, &status);
      SetQueryResult(&r, status, ToJsonArray(records), "records");
    });
  });

  server->Get("/api/records/transfer", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      bridge::OpResult status;
      const int limit =
          req.has_param("limit") ? std::atoi(req.get_param_value("limit").c_str()) : 0;
      const auto records = ctx.bridge.ListTransferRecords(limit, &status);
      SetQueryResult(&r, status, ToJsonArray(records), "records");
    });
  });

  server->Delete(R"(/api/records/transfer/(\d+))", [ctx](const httplib::Request& req,
                                                         httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx, &req](const GuardOutcome&, httplib::Response& r) {
      SetOpResult(
          &r, ctx.bridge.DeleteTransferRecord(QString::fromStdString(req.matches[1]).toLongLong()));
    });
  });
}

// ---- 欠费状态 ----
// 对应桌面客户端的 ArrearsManager（DataSafeboxClientQT/src/services/ArrearsManager.cpp）：
// 登录后拉一次，命中就在页面顶部挂一条提示条。数据直接走 BackendClient（认证侧接口），
// 不经守护进程——业务数据才走 DSCC-SDK。
//
// 刻意 fail-open：后端未配置或调不通时回 200 + 全 false，而不是错误码。欠费查询是
// 一条附加提示，它失败不该让整个前端 shell 报错——桌面端的
// onArrearsOverviewFetchFailed 也是这么处理的。
void RegisterArrearsRoute(httplib::Server* server, const cli_support::AppContext& ctx) {
  server->Get("/api/arrears", [ctx](const httplib::Request& req, httplib::Response& res) {
    Guarded(ctx, req, res, [&ctx](const GuardOutcome& outcome, httplib::Response& r) {
      QJsonObject body;
      body.insert(QStringLiteral("isArrears"), false);
      body.insert(QStringLiteral("isPaused"), false);

      if (ctx.backend.Enabled()) {
        const auto overview = ctx.backend.GetArrearsOverview(outcome.session.access_token);
        if (overview.ok) {
          body.insert(QStringLiteral("isArrears"), overview.is_arrears);
          body.insert(QStringLiteral("isPaused"), overview.is_paused);
          body.insert(QStringLiteral("balance"), overview.balance);
          body.insert(QStringLiteral("graceEndTime"),
                      overview.data.value(QStringLiteral("graceEndTime")));
          body.insert(QStringLiteral("owedInstances"),
                      overview.data.value(QStringLiteral("owedInstances")));
        }
      }
      SetJson(&r, 200, Dump(body));
    });
  });
}

// ---- 版本信息 ----
// 供 webui「关于」页展示当前版本，与 dv 命令行的 `dv version`/桌面客户端
// UpdateManager::currentVersion() 同源：都读自本次编译注入的 DV_VERSION
// （CMakeLists.txt 的 project(dv VERSION ...)），不在前端手写版本号。
// 静态信息，无需登录态，不接入 Guarded。
void RegisterVersionRoute(httplib::Server* server) {
  server->Get("/api/version", [](const httplib::Request&, httplib::Response& res) {
    QJsonObject body;
    body.insert(QStringLiteral("version"), QStringLiteral(DV_VERSION));
    SetJson(&res, 200, Dump(body));
  });
}

}  // namespace

void RegisterApiRoutes(httplib::Server* server, const cli_support::AppContext& ctx) {
  // 注意注册顺序：cpp-httplib 按注册先后匹配，静态路径必须先于同前缀的正则路径，
  // 否则 /api/messages/read-all 会被 /api/messages/([^/]+) 抢先吃掉。
  RegisterVersionRoute(server);
  RegisterArrearsRoute(server, ctx);
  RegisterDomainRoutes(server, ctx);
  RegisterInstanceRoutes(server, ctx);
  RegisterAuditRoutes(server, ctx);
  RegisterMessageRoutes(server, ctx);
  RegisterFsRoutes(server, ctx);
  // 记录路由要先于 stream_routes 注册 /api/transfers/([^/]+)/...：
  // /api/transfers/active 是静态路径，必须抢在同前缀的正则之前。
  RegisterRecordRoutes(server, ctx);
}

}  // namespace web
