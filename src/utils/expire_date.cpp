#include "expire_date.h"

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QTime>

namespace utils {
namespace {

// 当天的最后一秒。截止日期是"这一天仍然有效"，所以边界落在日末而不是日初。
QDateTime EndOfDay(const QDate& date) { return QDateTime(date, QTime(23, 59, 59), Qt::LocalTime); }

}  // namespace

bool ParseExpireDateToMs(const std::string& raw, int64_t* out_ms, std::string* error) {
  *out_ms = 0;
  // 用 QString::trimmed 而不是 utils::Trim：这个编译单元刻意不依赖 utils.cpp，
  // 好让不带终端层的 dvwebd 也能直接链接它。
  const QString text = QString::fromStdString(raw).trimmed();
  if (text.isEmpty()) {
    return true;  // 不填 = 永久
  }
  const std::string value = text.toStdString();

  QDate date = QDate::fromString(text, QStringLiteral("yyyy-MM-dd"));
  if (!date.isValid()) {
    date = QDate::fromString(text, QStringLiteral("yyyy/MM/dd"));
  }
  if (!date.isValid()) {
    if (error != nullptr) {
      *error = "授权截止日期格式不正确: " + value + "（支持 2026-07-30 或 2026/07/30）";
    }
    return false;
  }

  // 早于今天的截止日期一创建就已过期，后端不会拦（它只判 expireDate > 0），在这里挡下来
  // 比让用户拿到一个当场失效的授权要好。
  if (date < QDate::currentDate()) {
    if (error != nullptr) {
      *error = "授权截止日期不能早于今天: " + value;
    }
    return false;
  }

  const QDateTime deadline = EndOfDay(date);
  if (!deadline.isValid()) {
    if (error != nullptr) {
      *error = "授权截止日期超出可表示范围: " + value;
    }
    return false;
  }

  *out_ms = static_cast<int64_t>(deadline.toMSecsSinceEpoch());
  return true;
}

std::string FormatExpireDate(int64_t expire_date_ms) {
  if (expire_date_ms <= 0) {
    return "永久";
  }
  return QDateTime::fromMSecsSinceEpoch(expire_date_ms)
      .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
      .toStdString();
}

int64_t ExpireDateFromToday(int days) {
  return static_cast<int64_t>(EndOfDay(QDate::currentDate().addDays(days)).toMSecsSinceEpoch());
}

}  // namespace utils
