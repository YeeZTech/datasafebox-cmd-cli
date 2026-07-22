#include "web/stream_routes.h"

#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <chrono>
#include <thread>

#include <httplib.h>

#include "web/job_registry.h"
#include "web/json_mapper.h"
#include "web/runtime_guard.h"
#include "web/web_session.h"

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

// 守卫 + 取出会话。流式端点同样不能绕过身份校验。
bool GuardStream(const cli_support::AppContext& ctx, const httplib::Request& req,
                 httplib::Response& res, GuardOutcome* outcome) {
  const auto cookie =
      SessionSigner::Verify(SessionSigner::ExtractFromHeader(req.get_header_value("Cookie")));
  *outcome = RuntimeGuard::Prepare(ctx, cookie);
  if (!outcome->ok) {
    SetError(&res, outcome->code, outcome->message);
    return false;
  }
  return true;
}

// SSE 响应头。no-cache/no-transform 阻止中间层缓冲，否则事件会被攒着不下发。
void PrepareSseHeaders(httplib::Response* res) {
  res->set_header("Cache-Control", "no-cache, no-transform");
  res->set_header("Connection", "keep-alive");
  // 反向代理（如 nginx）默认缓冲响应，会让 SSE 看起来"没有事件"。
  res->set_header("X-Accel-Buffering", "no");
}

std::string SseEvent(const char* event, const std::string& json) {
  return std::string("event: ") + event + "\ndata: " + json + "\n\n";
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

}  // namespace

void RegisterStreamRoutes(httplib::Server* server, const cli_support::AppContext& ctx) {
  // ---- 内核拦截事件流（对应 dv events）----
  server->Get("/api/events", [ctx](const httplib::Request& req, httplib::Response& res) {
    GuardOutcome guard;
    if (!GuardStream(ctx, req, res, &guard)) {
      return;
    }
    const int domain_filter =
        req.has_param("domain") ? std::atoi(req.get_param_value("domain").c_str()) : 0;
    PrepareSseHeaders(&res);
    res.set_chunked_content_provider(
        "text/event-stream", [ctx, domain_filter](size_t /*offset*/, httplib::DataSink& sink) {
          // StreamEvents 是阻塞调用，回调返回 false 即结束订阅。这里把
          // "sink 是否还可写"直接作为继续与否的依据：浏览器一断开就收摊。
          ctx.bridge.StreamEvents(domain_filter, [&sink](const bridge::EventInfo& event) {
            const std::string chunk = SseEvent("kernel", Dump(ToJson(event)));
            return sink.write(chunk.data(), chunk.size());
          });
          sink.done();
          return false;  // 流已结束
        });
  });

  // ---- 实例运行态流（对应 dv instance monitor）----
  server->Get(R"(/api/instances/([^/]+)/status-stream)", [ctx](const httplib::Request& req,
                                                               httplib::Response& res) {
    GuardOutcome guard;
    if (!GuardStream(ctx, req, res, &guard)) {
      return;
    }
    const QString instance_code = Q(req.matches[1]);
    PrepareSseHeaders(&res);
    res.set_chunked_content_provider(
        "text/event-stream", [ctx, instance_code](size_t /*offset*/, httplib::DataSink& sink) {
          ctx.bridge.StreamInstanceStatus(
              instance_code, [&sink](const bridge::InstanceStatusInfo& status) {
                const std::string chunk = SseEvent("status", Dump(ToJson(status)));
                return sink.write(chunk.data(), chunk.size());
              });
          sink.done();
          return false;
        });
  });

  // ---- 长耗时文件操作：启动后台作业，返回 jobId ----

  server->Post(R"(/api/instances/([^/]+)/import)",
               [ctx](const httplib::Request& req, httplib::Response& res) {
                 GuardOutcome guard;
                 if (!GuardStream(ctx, req, res, &guard)) {
                   return;
                 }
                 QJsonObject body;
                 QString error;
                 if (!ParseJsonObject(req.body, &body, &error)) {
                   SetError(&res, 2, error);
                   return;
                 }
                 const QString path = body.value(QStringLiteral("path")).toString().trimmed();
                 if (path.isEmpty()) {
                   SetError(&res, 2, QStringLiteral("path 不能为空"));
                   return;
                 }
                 const QString instance_code = Q(req.matches[1]);
                 const std::string job_id = JobRegistry::Instance().Start(
                     [ctx, instance_code, path](const bridge::DsccBridge::ProgressFn& progress) {
                       return ctx.bridge.ImportFileToInstance(instance_code, path, progress);
                     });
                 QJsonObject created;
                 created.insert(QStringLiteral("jobId"), Q(job_id));
                 SetJson(&res, 202, Dump(created));
               });

  server->Post("/api/encrypt", [ctx](const httplib::Request& req, httplib::Response& res) {
    GuardOutcome guard;
    if (!GuardStream(ctx, req, res, &guard)) {
      return;
    }
    QJsonObject body;
    QString error;
    if (!ParseJsonObject(req.body, &body, &error)) {
      SetError(&res, 2, error);
      return;
    }
    const QString src = body.value(QStringLiteral("srcFile")).toString().trimmed();
    const QString dst = body.value(QStringLiteral("dstFile")).toString().trimmed();
    const QString pub_key = body.value(QStringLiteral("publicKey")).toString().trimmed();
    if (src.isEmpty() || dst.isEmpty() || pub_key.isEmpty()) {
      SetError(&res, 2, QStringLiteral("srcFile / dstFile / publicKey 均为必填"));
      return;
    }
    const std::string job_id = JobRegistry::Instance().Start(
        [ctx, src, dst, pub_key](const bridge::DsccBridge::ProgressFn& progress) {
          return ctx.bridge.EncryptFile(src, dst, pub_key, progress);
        });
    QJsonObject created;
    created.insert(QStringLiteral("jobId"), Q(job_id));
    SetJson(&res, 202, Dump(created));
  });

  // ---- 作业进度订阅 ----
  server->Get(
      R"(/api/jobs/([^/]+)/events)", [ctx](const httplib::Request& req, httplib::Response& res) {
        GuardOutcome guard;
        if (!GuardStream(ctx, req, res, &guard)) {
          return;
        }
        const std::string job_id = req.matches[1];
        JobSnapshot probe;
        if (!JobRegistry::Instance().Get(job_id, &probe)) {
          SetError(&res, 5, QStringLiteral("未找到作业: ") + Q(job_id));
          return;
        }
        PrepareSseHeaders(&res);
        res.set_chunked_content_provider(
            "text/event-stream", [job_id](size_t /*offset*/, httplib::DataSink& sink) {
              // 轮询作业快照下推。作业本身在独立线程跑，这里断开不影响它继续完成。
              JobSnapshot snapshot;
              uint64_t last_processed = UINT64_MAX;
              while (JobRegistry::Instance().Get(job_id, &snapshot)) {
                if (snapshot.processed != last_processed || snapshot.finished) {
                  last_processed = snapshot.processed;
                  QJsonObject body;
                  body.insert(QStringLiteral("processed"), static_cast<qint64>(snapshot.processed));
                  body.insert(QStringLiteral("total"), static_cast<qint64>(snapshot.total));
                  body.insert(QStringLiteral("finished"), snapshot.finished);
                  if (snapshot.finished) {
                    body.insert(QStringLiteral("ok"), snapshot.ok);
                    body.insert(QStringLiteral("code"), snapshot.code);
                    body.insert(QStringLiteral("message"), snapshot.message);
                  }
                  const std::string chunk =
                      SseEvent(snapshot.finished ? "done" : "progress", Dump(body));
                  if (!sink.write(chunk.data(), chunk.size())) {
                    break;  // 浏览器已断开
                  }
                }
                if (snapshot.finished) {
                  break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
              }
              sink.done();
              return false;
            });
      });
}

}  // namespace web
