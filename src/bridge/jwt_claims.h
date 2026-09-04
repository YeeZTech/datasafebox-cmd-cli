#ifndef DATASAFEBOX_CMD_CLI_SRC_BRIDGE_JWT_CLAIMS_H_
#define DATASAFEBOX_CMD_CLI_SRC_BRIDGE_JWT_CLAIMS_H_

#include <QJsonObject>
#include <QString>

namespace bridge {

// 解析 token 里的 JWT payload（base64url），失败返回空对象。与桌面端
// CasdoorHelper::parseJwtClaims 保持一致。不校验签名，仅本地读取 claims。
QJsonObject ParseJwtClaims(const QString& token);

// 按 exp claim 判断 token 是否已过期（预留少量时钟偏差）。exp 缺失或
// token 解析失败时返回 false（fail-open，交由服务端最终裁决）。
bool IsJwtExpired(const QString& token);

// 登录过期文案的唯一来源。命令行、守护进程与网关都必须报同一句话：任何一处
// 单独抄一遍字面量，日后改文案就会漏改，用户在不同命令上看到不同说法。
inline constexpr char kSessionExpiredMessage[] = "登录已过期，请使用 'dv auth login' 重新登录。";

}  // namespace bridge

#endif  // DATASAFEBOX_CMD_CLI_SRC_BRIDGE_JWT_CLAIMS_H_
