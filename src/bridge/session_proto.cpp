#include "bridge/session_proto.h"

#include <QDateTime>

namespace bridge {

void SessionToLoginRequest(const Session& session, dvagent::v1::LoginRequest* req) {
  if (req == nullptr) {
    return;
  }
  req->set_user_id(session.user_id.toStdString());
  req->set_user_name(session.user_name.toStdString());
  req->set_display_name(session.display_name.toStdString());
  req->set_access_token(session.access_token.toStdString());
  req->set_refresh_token(session.refresh_token.toStdString());
  req->set_server_url(session.server_url.toStdString());
  req->set_owner(session.owner.toStdString());
  req->set_avatar(session.avatar.toStdString());
  req->set_login_time(session.login_time.toStdString());
}

Session SessionFromLoginRequest(const dvagent::v1::LoginRequest& req) {
  Session session;
  session.user_id = QString::fromStdString(req.user_id());
  session.user_name = QString::fromStdString(req.user_name());
  session.display_name = QString::fromStdString(req.display_name());
  session.access_token = QString::fromStdString(req.access_token());
  session.refresh_token = QString::fromStdString(req.refresh_token());
  session.server_url = QString::fromStdString(req.server_url());
  session.owner = QString::fromStdString(req.owner());
  session.avatar = QString::fromStdString(req.avatar());
  session.login_time = QString::fromStdString(req.login_time());
  if (session.login_time.isEmpty()) {
    session.login_time =
        QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
  }
  return session;
}

}  // namespace bridge
