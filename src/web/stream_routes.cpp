#include "web/stream_routes.h"

#define CPPHTTPLIB_OPENSSL_SUPPORT
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <chrono>
#include <memory>
#include <thread>

#include <httplib.h>

#include "web/job_registry.h"
#include "web/json_mapper.h"
#include "web/runtime_guard.h"
#include "web/stream_gate.h"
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
//
// subscription_only：进度订阅端点置真，跳过 EnsureSession——它会去抢守护进程的
// op_mutex_，而那把锁正被要观察的长任务持有（详见 RuntimeGuard::PrepareForSubscription）。
bool GuardStream(const cli_support::AppContext& ctx, const httplib::Request& req,
                 httplib::Response& res, GuardOutcome* outcome, bool subscription_only = false) {
  const auto cookie =
      SessionSigner::Verify(SessionSigner::ExtractFromHeader(req.get_header_value("Cookie")));
  *outcome = subscription_only ? RuntimeGuard::PrepareForSubscription(ctx, cookie)
                               : RuntimeGuard::Prepare(ctx, cookie);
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

// SSE 注释行。EventSource 规范要求客户端忽略以冒号开头的行，因此这是一条"只占
// 字节、不触发任何事件监听器"的保活帧。
constexpr const char kSseComment[] = ": ping\n\n";

// 收到守护进程心跳时的统一处置：这是长连接**唯一**能发现下游已经断开的时机。
//
// 返回 false 表示这条订阅到此为止（上层据此 TryCancel 并让 content provider
// 返回，httplib 随后才会 close 掉那个 socket）。三种情况都要收摊：
//   - 正在关停：主动让路，否则 Server::stop() 的 join 要一直等下去；
//   - sink 已不可写：is_writable() = select_write() && is_socket_alive()，后者
//     用 MSG_PEEK 认得出对端发来的 FIN，所以浏览器关掉标签页这里立刻能看出来；
//   - 写失败：连接已经断了。
bool PulseAlive(httplib::DataSink& sink) {
  if (StreamGate::IsShuttingDown()) {
    return false;
  }
  if (!sink.is_writable()) {
    return false;
  }
  return sink.write(kSseComment, sizeof(kSseComment) - 1);
}

// 长连接准入：拿不到名额就回 503，绝不能硬挂上去。httplib 一个连接占一个工作
// 线程，放任长连接无限增长会把线程池吃光，届时连 /api/healthz 都排不上队。
bool AcquireStreamSlot(httplib::Response* res, std::shared_ptr<void>* slot) {
  *slot = StreamGate::TryAcquire();
  if (*slot != nullptr) {
    return true;
  }
  res->status = 503;
  res->set_content(ErrorBody(1, QStringLiteral("实时连接数已达上限，请关闭部分页面后重试。")),
                   "application/json; charset=utf-8");
  return false;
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
    // subscription_only：只读订阅，不必调 EnsureSession 去抢守护进程的 op_mutex_
    // ——那把锁可能正被一个长达数分钟的加密作业攥着，届时"打开一个页面"会先干等
    // 20 秒再超时。与 /api/jobs、/api/transfers 两条订阅流的处置一致。
    if (!GuardStream(ctx, req, res, &guard, /*subscription_only=*/true)) {
      return;
    }
    std::shared_ptr<void> slot;
    if (!AcquireStreamSlot(&res, &slot)) {
      return;
    }
    const int domain_filter =
        req.has_param("domain") ? std::atoi(req.get_param_value("domain").c_str()) : 0;
    PrepareSseHeaders(&res);
    // slot 捕获进 lambda：provider 销毁时名额自动归还。
    res.set_chunked_content_provider(
        "text/event-stream",
        [ctx, domain_filter, slot](size_t /*offset*/, httplib::DataSink& sink) {
          // StreamEvents 是阻塞调用，回调返回 false 即结束订阅。
          //
          // 注意"浏览器断开"只能在**有帧可处理**的时候才发现得了：空闲域可以几
          // 小时不产生任何拦截事件，若只靠真实事件驱动，这个线程会永远卡在
          // gRPC Read 上，连同已 accept 的 socket 一起泄漏（socket 停在
          // CLOSE_WAIT，线程再也回不到池子里）。守护进程侧的 2s 心跳正是为此存在。
          ctx.bridge.StreamEvents(domain_filter, [&sink](const bridge::EventInfo& event) {
            if (event.heartbeat) {
              return PulseAlive(sink);
            }
            const std::string chunk = SseEvent("kernel", Dump(ToJson(event)));
            return sink.write(chunk.data(), chunk.size());
          });
          sink.done();
          return false;  // 流已结束
        });
  });

  // ---- 实例运行态流（对应 dv instance monitor）----
  server->Get(R"(/api/instances/([^/]+)/status-stream)",
              [ctx](const httplib::Request& req, httplib::Response& res) {
                GuardOutcome guard;
                // 同 /api/events：只读订阅，不抢 op_mutex_。
                if (!GuardStream(ctx, req, res, &guard, /*subscription_only=*/true)) {
                  return;
                }
                std::shared_ptr<void> slot;
                if (!AcquireStreamSlot(&res, &slot)) {
                  return;
                }
                const QString instance_code = Q(req.matches[1]);
                PrepareSseHeaders(&res);
                res.set_chunked_content_provider(
                    "text/event-stream",
                    [ctx, instance_code, slot](size_t /*offset*/, httplib::DataSink& sink) {
                      // 心跳的必要性同 /api/events：一个稳定运行、无人访问的实例可以长时间
                      // 既不变 state 也不变 last_event_ts，只按状态变化下推等于永久静默。
                      ctx.bridge.StreamInstanceStatus(
                          instance_code, [&sink](const bridge::InstanceStatusInfo& status) {
                            if (status.heartbeat) {
                              return PulseAlive(sink);
                            }
                            const std::string chunk = SseEvent("status", Dump(ToJson(status)));
                            return sink.write(chunk.data(), chunk.size());
                          });
                      sink.done();
                      return false;
                    });
              });

  // ---- Soketi 推送与后台同步变更流（单页单连接，避免高频轮询）----
  server->Get("/api/data-changes", [ctx](const httplib::Request& req, httplib::Response& res) {
    GuardOutcome guard;
    if (!GuardStream(ctx, req, res, &guard, /*subscription_only=*/true)) {
      return;
    }
    std::shared_ptr<void> slot;
    if (!AcquireStreamSlot(&res, &slot)) {
      return;
    }
    PrepareSseHeaders(&res);
    res.set_chunked_content_provider(
        "text/event-stream", [ctx, slot](size_t /*offset*/, httplib::DataSink& sink) {
          ctx.bridge.StreamDataChanges([&sink](const bridge::DataChangeInfo& change) {
            if (change.heartbeat) {
              return PulseAlive(sink);
            }
            const std::string chunk = SseEvent("change", Dump(ToJson(change)));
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
                 if (job_id.empty()) {
                   SetError(&res, 1, QStringLiteral("并发任务数已达上限，请稍后再试。"));
                   return;
                 }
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
    // dstFile 可省略：留空时由守护进程按 <源文件名>.sealed 推导（重名则 " (N)"），
    // 并在收尾帧回传实际路径。浏览器看不到那台机器的文件系统，推导不了重名。
    const QString dst = body.value(QStringLiteral("dstFile")).toString().trimmed();
    const QString pub_key = body.value(QStringLiteral("publicKey")).toString().trimmed();
    // 归属安全域为必填：守护进程按 domainCode 查权威公钥加密，禁止脱离安全域自传任意公钥。
    const QString domain_code = body.value(QStringLiteral("domainCode")).toString().trimmed();
    if (src.isEmpty() || domain_code.isEmpty()) {
      SetError(&res, 2, QStringLiteral("srcFile / domainCode 均为必填"));
      return;
    }
    const std::string job_id = JobRegistry::Instance().StartRich(
        [ctx, src, dst, pub_key, domain_code](const JobRegistry::Handle& handle) {
          QString result_path;
          const bridge::OpResult result = ctx.bridge.EncryptFile(
              src, dst, pub_key, domain_code,
              [&handle](quint64 processed, quint64 total) { handle.SetProgress(processed, total); },
              &result_path);
          handle.SetResultPath(result_path);
          return result;
        });
    if (job_id.empty()) {
      SetError(&res, 1, QStringLiteral("并发任务数已达上限，请稍后再试。"));
      return;
    }
    QJsonObject created;
    created.insert(QStringLiteral("jobId"), Q(job_id));
    SetJson(&res, 202, Dump(created));
  });

  // ---- 点对点文件传输：发送端（对应控制台的"发送到命令行客户端"）----
  // 文件内容走 WebRTC 直传，不经服务器。
  server->Post("/api/transfer/send", [ctx](const httplib::Request& req, httplib::Response& res) {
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
    const QString domain_code = body.value(QStringLiteral("domainCode")).toString().trimmed();
    // 传输归守护进程的 TransferManager 所有，网关只是转发：网关重启、浏览器关掉，
    // 传输都照跑（取件码有效期 1 小时，对方随时可能来取）。
    QString transfer_id;
    const bridge::OpResult result = ctx.bridge.StartTransfer(path, domain_code, &transfer_id);
    if (!result.ok) {
      SetError(&res, result.code == 0 ? 1 : result.code, result.error);
      return;
    }
    QJsonObject created;
    created.insert(QStringLiteral("transferId"), transfer_id);
    SetJson(&res, 202, Dump(created));
  });

  // ---- 点对点文件传输：接收端（凭控制台生成的取件码取件）----
  //
  // 与 `dv transfer recv` 的分工：那条命令在 dv 自己的进程内直连，落盘文件属调用
  // 用户；这条由守护进程代收，文件属 root。Web 端没有第三条路——dvwebd 以 dvweb
  // 用户 + ProtectSystem=strict 运行写不了 /root，而浏览器自己做 WebRTC 会把文件
  // 收到浏览器所在的机器上，收完没法导入本机实例。
  //
  // 取件同样归守护进程的 TransferManager 所有：关掉页面、网关重启都不中断，
  // 中止只能显式调 /api/transfers/{id}/cancel。
  server->Post("/api/transfer/recv", [ctx](const httplib::Request& req, httplib::Response& res) {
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
    const QString room_code = body.value(QStringLiteral("roomCode")).toString().trimmed();
    if (room_code.isEmpty()) {
      SetError(&res, 2, QStringLiteral("roomCode 不能为空"));
      return;
    }
    // 空目录交给守护进程决定（退回它的 HOME）：目录是否存在、是否可写、是否落在
    // 禁区，都必须在**守护进程的视角**下判定，网关自己看到的文件树是不全的。
    const QString output_dir = body.value(QStringLiteral("outputDir")).toString().trimmed();
    QString transfer_id;
    const bridge::OpResult result = ctx.bridge.StartReceive(room_code, output_dir, &transfer_id);
    if (!result.ok) {
      SetError(&res, result.code == 0 ? 1 : result.code, result.error);
      return;
    }
    QJsonObject created;
    created.insert(QStringLiteral("transferId"), transfer_id);
    SetJson(&res, 202, Dump(created));
  });

  // ---- 传输进度订阅：可反复挂载/断开，断开不中止传输 ----
  server->Get(R"(/api/transfers/([^/]+)/events)", [ctx](const httplib::Request& req,
                                                        httplib::Response& res) {
    GuardOutcome guard;
    if (!GuardStream(ctx, req, res, &guard, /*subscription_only=*/true)) {
      return;
    }
    std::shared_ptr<void> slot;
    if (!AcquireStreamSlot(&res, &slot)) {
      return;
    }
    const QString transfer_id = Q(req.matches[1]);
    PrepareSseHeaders(&res);
    res.set_chunked_content_provider(
        "text/event-stream", [ctx, transfer_id, slot](size_t /*offset*/, httplib::DataSink& sink) {
          // 守护进程侧每 2s 至少发一帧（心跳），等待对端期间也不会静默——十分钟
          // 不发字节正是反向代理和浏览器空闲计时器掐断 SSE 的时长。
          bool disconnected = false;
          QString result_path;
          const bridge::OpResult result = ctx.bridge.WatchTransfer(
              transfer_id,
              [&sink, &disconnected](const bridge::TransferUpdate& update) {
                // 关停中主动松手：传输由 TransferManager 持有，不绑在这次订阅上，
                // 断开观察不影响它继续跑。否则这个线程会拖住 Server::stop()。
                if (StreamGate::IsShuttingDown()) {
                  disconnected = true;
                  return false;
                }
                QJsonObject body;
                body.insert(QStringLiteral("stage"), update.stage);
                body.insert(QStringLiteral("stageText"),
                            JobStageText(static_cast<JobStage>(update.stage)));
                body.insert(QStringLiteral("direction"), update.direction);
                body.insert(QStringLiteral("processed"), static_cast<qint64>(update.processed));
                body.insert(QStringLiteral("total"), static_cast<qint64>(update.total));
                body.insert(QStringLiteral("finished"), false);
                if (!update.room_code.isEmpty()) {
                  body.insert(QStringLiteral("roomCode"), update.room_code);
                }
                if (!update.file_name.isEmpty()) {
                  body.insert(QStringLiteral("fileName"), update.file_name);
                }
                if (!update.file_path.isEmpty()) {
                  body.insert(QStringLiteral("filePath"), update.file_path);
                }
                const std::string chunk = SseEvent("progress", Dump(body));
                if (sink.write(chunk.data(), chunk.size())) {
                  return true;
                }
                // 浏览器断开：停止观察，**传输继续**。
                disconnected = true;
                return false;
              },
              &result_path);

          // 只有真正跑到终态才发 done。浏览器已经断开时不必也不该再写：那既写不出去，
          // 语义上也不对——传输并没有结束，只是没人在看了。
          if (!disconnected) {
            QJsonObject body;
            body.insert(QStringLiteral("finished"), true);
            body.insert(QStringLiteral("stage"), static_cast<int>(JobStage::kFinished));
            body.insert(QStringLiteral("stageText"), JobStageText(JobStage::kFinished));
            body.insert(QStringLiteral("ok"), result.ok);
            body.insert(QStringLiteral("code"), result.code);
            body.insert(QStringLiteral("message"), result.error);
            // 取件任务的落盘路径。同名文件会被追加 " (1)" 后缀，前端拿目录加文件名
            // 拼不出来——而"收完接着导入实例"正需要这条确切路径。
            if (!result_path.isEmpty()) {
              body.insert(QStringLiteral("filePath"), result_path);
            }
            const std::string chunk = SseEvent("done", Dump(body));
            sink.write(chunk.data(), chunk.size());
          }
          sink.done();
          return false;
        });
  });

  server->Post(R"(/api/transfers/([^/]+)/cancel)",
               [ctx](const httplib::Request& req, httplib::Response& res) {
                 GuardOutcome guard;
                 if (!GuardStream(ctx, req, res, &guard)) {
                   return;
                 }
                 const bridge::OpResult result = ctx.bridge.CancelTransfer(Q(req.matches[1]));
                 if (!result.ok) {
                   SetError(&res, result.code == 0 ? 1 : result.code, result.error);
                   return;
                 }
                 QJsonObject ok;
                 ok.insert(QStringLiteral("ok"), true);
                 SetJson(&res, 200, Dump(ok));
               });

  // ---- 作业取消 ----
  server->Post(R"(/api/jobs/([^/]+)/cancel)",
               [ctx](const httplib::Request& req, httplib::Response& res) {
                 GuardOutcome guard;
                 if (!GuardStream(ctx, req, res, &guard)) {
                   return;
                 }
                 const std::string job_id = req.matches[1];
                 if (!JobRegistry::Instance().Cancel(job_id)) {
                   SetError(&res, 5, QStringLiteral("未找到作业: ") + Q(job_id));
                   return;
                 }
                 QJsonObject ok;
                 ok.insert(QStringLiteral("ok"), true);
                 SetJson(&res, 200, Dump(ok));
               });

  // ---- 作业进度订阅 ----
  server->Get(R"(/api/jobs/([^/]+)/events)", [ctx](const httplib::Request& req,
                                                   httplib::Response& res) {
    GuardOutcome guard;
    if (!GuardStream(ctx, req, res, &guard, /*subscription_only=*/true)) {
      return;
    }
    const std::string job_id = req.matches[1];
    JobSnapshot probe;
    if (!JobRegistry::Instance().Get(job_id, &probe)) {
      SetError(&res, 5, QStringLiteral("未找到作业: ") + Q(job_id));
      return;
    }
    std::shared_ptr<void> slot;
    if (!AcquireStreamSlot(&res, &slot)) {
      return;
    }
    PrepareSseHeaders(&res);
    res.set_chunked_content_provider("text/event-stream", [job_id, slot](size_t /*offset*/,
                                                                         httplib::DataSink& sink) {
      // 轮询作业快照下推。作业本身在独立线程跑，这里断开不影响它继续完成。
      JobSnapshot snapshot;
      uint64_t last_processed = UINT64_MAX;
      JobStage last_stage = JobStage::kFinished;
      QString last_room_code;
      bool first = true;
      auto last_sent = std::chrono::steady_clock::now();
      while (JobRegistry::Instance().Get(job_id, &snapshot)) {
        // 关停中主动松手，理由同 /api/transfers/.../events：作业在自己的线程上
        // 跑完，这里久留只会把 Server::stop() 的 join 拖成分钟级。
        if (StreamGate::IsShuttingDown()) {
          break;
        }
        // 大文件加密/导入可能长时间没有可上报的字节级进度（SDK 不总是提供
        // total，见 EncryptFile 的 ProgressFn 注释），若这期间只按"有无变化"
        // 判定要不要下推，会整段时间一个字节都不写。SSH 端口转发/反向代理/
        // 浏览器的空闲连接计时器正是靠"多久没收到字节"掐断连接的——真正的
        // done 帧因此可能永远送不到已经被判定为死连接的浏览器。这里补一条
        // 2s 心跳强制下推，与 /api/transfers/.../events 那条心跳同一动机、
        // 同一周期。
        const auto now = std::chrono::steady_clock::now();
        const bool heartbeat_due =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - last_sent).count() >= 2000;
        // 变更判定必须同时看 stage 与 roomCode：传输作业从"申请取件码"跳到
        // "等待对端"时携带着取件码却一个字节都没动，只比 processed 的话这一
        // 帧永远推不出去，前端就永远拿不到码。
        const bool changed = first || snapshot.finished || snapshot.processed != last_processed ||
                             snapshot.stage != last_stage || snapshot.room_code != last_room_code ||
                             heartbeat_due;
        if (changed) {
          first = false;
          last_processed = snapshot.processed;
          last_stage = snapshot.stage;
          last_room_code = snapshot.room_code;
          last_sent = now;
          QJsonObject body;
          body.insert(QStringLiteral("processed"), static_cast<qint64>(snapshot.processed));
          body.insert(QStringLiteral("total"), static_cast<qint64>(snapshot.total));
          body.insert(QStringLiteral("finished"), snapshot.finished);
          body.insert(QStringLiteral("stage"), static_cast<int>(snapshot.stage));
          body.insert(QStringLiteral("stageText"), JobStageText(snapshot.stage));
          if (!snapshot.room_code.isEmpty()) {
            body.insert(QStringLiteral("roomCode"), snapshot.room_code);
          }
          if (!snapshot.file_name.isEmpty()) {
            body.insert(QStringLiteral("fileName"), snapshot.file_name);
          }
          if (snapshot.finished) {
            body.insert(QStringLiteral("ok"), snapshot.ok);
            body.insert(QStringLiteral("code"), snapshot.code);
            body.insert(QStringLiteral("message"), snapshot.message);
            if (!snapshot.result_path.isEmpty()) {
              body.insert(QStringLiteral("resultPath"), snapshot.result_path);
            }
          }
          const std::string chunk = SseEvent(snapshot.finished ? "done" : "progress", Dump(body));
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
