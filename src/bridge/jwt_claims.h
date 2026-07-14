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

}  // namespace bridge

#endif  // DATASAFEBOX_CMD_CLI_SRC_BRIDGE_JWT_CLAIMS_H_
