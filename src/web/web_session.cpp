#include "web/web_session.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include <openssl/hmac.h>
#include <openssl/rand.h>

#include "bridge/app_paths.h"

namespace web {
namespace {

constexpr int kSecretBytes = 32;

QString SecretFilePath() { return app_paths::DataRoot() + QStringLiteral("/webd_cookie_secret"); }

// base64url（无填充）：cookie 值不能含 '+' '/' '='，用 URL 安全字母表。
QByteArray B64UrlEncode(const QByteArray& raw) {
  return raw.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

QByteArray B64UrlDecode(const QByteArray& text) {
  return QByteArray::fromBase64(text,
                                QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

QByteArray Hmac(const QByteArray& key, const QByteArray& payload) {
  unsigned char out[EVP_MAX_MD_SIZE] = {0};
  unsigned int out_len = 0;
  HMAC(EVP_sha256(), key.constData(), key.size(),
       reinterpret_cast<const unsigned char*>(payload.constData()),
       static_cast<size_t>(payload.size()), out, &out_len);
  return QByteArray(reinterpret_cast<const char*>(out), static_cast<int>(out_len));
}

// 定时比较：避免按字节短路比较泄漏签名前缀，给出逐字节爆破签名的可乘之机。
bool ConstantTimeEquals(const QByteArray& lhs, const QByteArray& rhs) {
  if (lhs.size() != rhs.size()) {
    return false;
  }
  unsigned char diff = 0;
  for (int i = 0; i < lhs.size(); ++i) {
    diff |= static_cast<unsigned char>(lhs[i]) ^ static_cast<unsigned char>(rhs[i]);
  }
  return diff == 0;
}

}  // namespace

QByteArray SessionSigner::secret_;

bool SessionSigner::Init(QString* error) {
  QString ensure_error;
  if (!app_paths::EnsureDataRoot(&ensure_error)) {
    if (error != nullptr) {
      *error = QStringLiteral("无法创建数据目录: ") + ensure_error;
    }
    return false;
  }

  const QString path = SecretFilePath();
  QFile file(path);
  if (file.exists()) {
    if (!file.open(QIODevice::ReadOnly)) {
      if (error != nullptr) {
        *error = QStringLiteral("无法读取 cookie 签名密钥: ") + path;
      }
      return false;
    }
    secret_ = file.readAll();
    file.close();
    if (secret_.size() >= kSecretBytes) {
      return true;
    }
    // 长度不足说明文件被截断/损坏，重新生成而不是带着弱密钥继续跑。
  }

  QByteArray fresh(kSecretBytes, '\0');
  if (RAND_bytes(reinterpret_cast<unsigned char*>(fresh.data()), kSecretBytes) != 1) {
    if (error != nullptr) {
      *error = QStringLiteral("无法生成 cookie 签名密钥（RAND_bytes 失败）");
    }
    return false;
  }

  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    if (error != nullptr) {
      *error = QStringLiteral("无法写入 cookie 签名密钥: ") + path;
    }
    return false;
  }
  // 收权必须在写入之前：open 按 umask 建出的文件通常是 0644，先写后 chmod 会让
  // 密钥有一段时间以全局可读的形式躺在磁盘上。此刻文件还是空的，收权没有代价。
  // 密钥等价于"任意签发会话的能力"。
  if (!file.setPermissions(QFile::ReadOwner | QFile::WriteOwner)) {
    file.close();
    QFile::remove(path);
    if (error != nullptr) {
      *error = QStringLiteral("无法设置 cookie 签名密钥权限为 0600: ") + path;
    }
    return false;
  }
  // 写入必须校验：短写会在磁盘上留下一份长度不足的密钥，下次启动会判定它损坏
  // 并重新生成，届时所有已签发的会话在毫无征兆的情况下集体失效。
  if (file.write(fresh) != fresh.size() || !file.flush()) {
    file.close();
    QFile::remove(path);
    if (error != nullptr) {
      *error = QStringLiteral("写入 cookie 签名密钥失败: ") + path;
    }
    return false;
  }
  file.close();

  secret_ = fresh;
  return true;
}

std::string SessionSigner::Issue(const QString& user_id, const QString& user_name,
                                 qint64 ttl_seconds) {
  const qint64 now = QDateTime::currentSecsSinceEpoch();
  QJsonObject payload;
  payload.insert(QStringLiteral("uid"), user_id);
  payload.insert(QStringLiteral("un"), user_name);
  payload.insert(QStringLiteral("iat"), now);
  payload.insert(QStringLiteral("exp"), now + ttl_seconds);

  const QByteArray raw = QJsonDocument(payload).toJson(QJsonDocument::Compact);
  const QByteArray encoded = B64UrlEncode(raw);
  const QByteArray signature = B64UrlEncode(Hmac(secret_, encoded));
  return (encoded + '.' + signature).toStdString();
}

std::optional<CookieIdentity> SessionSigner::Verify(const std::string& cookie_value) {
  if (cookie_value.empty() || secret_.isEmpty()) {
    return std::nullopt;
  }
  const QByteArray value = QByteArray::fromStdString(cookie_value);
  const int dot = value.lastIndexOf('.');
  if (dot <= 0 || dot == value.size() - 1) {
    return std::nullopt;
  }

  const QByteArray encoded = value.left(dot);
  const QByteArray signature = B64UrlDecode(value.mid(dot + 1));
  if (!ConstantTimeEquals(signature, Hmac(secret_, encoded))) {
    return std::nullopt;
  }

  QJsonParseError parse_error{};
  const QJsonDocument document = QJsonDocument::fromJson(B64UrlDecode(encoded), &parse_error);
  if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
    return std::nullopt;
  }

  const QJsonObject payload = document.object();
  CookieIdentity identity;
  identity.user_id = payload.value(QStringLiteral("uid")).toString();
  identity.user_name = payload.value(QStringLiteral("un")).toString();
  identity.issued_at = static_cast<qint64>(payload.value(QStringLiteral("iat")).toDouble());
  identity.expires_at = static_cast<qint64>(payload.value(QStringLiteral("exp")).toDouble());

  if (identity.user_id.isEmpty()) {
    return std::nullopt;
  }
  if (identity.expires_at <= QDateTime::currentSecsSinceEpoch()) {
    return std::nullopt;
  }
  return identity;
}

std::string SessionSigner::BuildSetCookie(const std::string& cookie_value, qint64 ttl_seconds,
                                          bool secure) {
  std::string cookie =
      std::string(kCookieName) + "=" + cookie_value +
      "; HttpOnly; SameSite=Strict; Path=/; Max-Age=" + std::to_string(ttl_seconds);
  if (secure) {
    cookie += "; Secure";
  }
  return cookie;
}

std::string SessionSigner::BuildClearCookie(bool secure) {
  std::string cookie = std::string(kCookieName) + "=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0";
  if (secure) {
    cookie += "; Secure";
  }
  return cookie;
}

std::string SessionSigner::ExtractFromHeader(const std::string& cookie_header) {
  const std::string needle = std::string(kCookieName) + "=";
  size_t pos = cookie_header.find(needle);
  while (pos != std::string::npos) {
    // 必须落在某个 cookie 的起始处，否则 "xdvweb_session=" 之类的后缀会被误匹配。
    const bool at_start =
        pos == 0 || cookie_header[pos - 1] == ' ' || cookie_header[pos - 1] == ';';
    if (at_start) {
      const size_t begin = pos + needle.size();
      const size_t end = cookie_header.find(';', begin);
      return cookie_header.substr(begin,
                                  end == std::string::npos ? std::string::npos : end - begin);
    }
    pos = cookie_header.find(needle, pos + 1);
  }
  return std::string();
}

}  // namespace web
