#include "telemetry/sentry_context.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDateTime>
#include <QLocale>
#include <QSysInfo>
#include <QThread>
#include <QTimeZone>
#include <QVariantMap>
#include <fstream>
#include <string>

#include <sys/sysinfo.h>

#include "bridge/app_paths.h"
#include "config/cli_config.h"
#include "telemetry/sentry_client.h"

namespace telemetry {
namespace {

// 不变的那一半 device 字段，启动时采一次。sentry_set_context 是整体替换而非
// 合并，所以刷新易变字段时必须把这些一起重发，否则会把它们抹掉。
QVariantMap g_static_device;
QString g_app_version;
QString g_app_start_time;

// 逐行扫 /proc 下的伪文件，取第一个匹配前缀的行的剩余部分。
//
// 刻意用 std::ifstream 而不是 QFile：/proc 里的文件 stat 出来 st_size 恒为 0，
// 而 QFile::atEnd() 是拿 size() 和 pos() 比的，于是循环一次都不会进——这些字段
// 会全部悄悄变成空值（第一版就踩了这个坑，事件里 boot_time / cpu_description /
// app_memory 齐齐消失）。std::getline 只看真正的 EOF，不受 st_size 影响。
QString ReadProcField(const char* path, const std::string& prefix) {
  std::ifstream file(path);
  if (!file.is_open()) {
    return QString();
  }
  std::string line;
  while (std::getline(file, line)) {
    if (line.rfind(prefix, 0) == 0) {
      return QString::fromLatin1(line.c_str() + prefix.size()).trimmed();
    }
  }
  return QString();
}

// 本进程的常驻集，单位字节（取不到时为 0）。/proc/self/status 的 VmRSS 以 kB 计。
qint64 ProcessMemoryUsage() {
  const QString vm_rss = ReadProcField("/proc/self/status", "VmRSS:");
  if (vm_rss.isEmpty()) {
    return 0;
  }
  // 形如 "12345 kB"，只要前面的数字。刻意不用 QString::split：它的
  // SkipEmptyParts 枚举在 Qt5/Qt6 之间换了位置，而这里根本不需要分词。
  bool ok = false;
  const qint64 kb = vm_rss.left(vm_rss.indexOf(QLatin1Char(' '))).toLongLong(&ok);
  return ok ? kb * 1024 : 0;
}

// 系统启动时刻，ISO-8601 UTC。/proc/stat 的 btime 是 epoch 秒。
QString BootTimeIso() {
  const QString btime = ReadProcField("/proc/stat", "btime");
  if (btime.isEmpty()) {
    return QString();
  }
  bool ok = false;
  const qint64 secs = btime.toLongLong(&ok);
  if (!ok || secs <= 0) {
    return QString();
  }
  return QDateTime::fromSecsSinceEpoch(secs, Qt::UTC).toString(Qt::ISODate);
}

// CPU 型号名，例如 "AMD Ryzen 7 5800H with Radeon Graphics"。
// x86 用 "model name"，aarch64 的 /proc/cpuinfo 没有这一项，退回 "Model"。
QString CpuDescription() {
  QString model = ReadProcField("/proc/cpuinfo", "model name");
  if (model.isEmpty()) {
    model = ReadProcField("/proc/cpuinfo", "Model");
  }
  // 上面取到的是 "model name\t: xxx" 去掉前缀后的部分，仍带着分隔冒号。
  if (model.startsWith(QLatin1Char(':'))) {
    model = model.mid(1).trimmed();
  }
  return model;
}

}  // namespace

void InstallStartupContexts(const QString& app_name, const QString& app_version) {
  g_app_version = app_version;
  g_app_start_time = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

  g_static_device = QVariantMap{{QStringLiteral("arch"), QSysInfo::currentCpuArchitecture()},
                                {QStringLiteral("model"), QSysInfo::prettyProductName()},
                                // 这三个二进制都跑在服务器/工作站上，没有移动端形态。
                                {QStringLiteral("family"), QStringLiteral("Server")},
                                {QStringLiteral("processor_count"), QThread::idealThreadCount()}};
  if (const QString boot = BootTimeIso(); !boot.isEmpty()) {
    g_static_device.insert(QStringLiteral("boot_time"), boot);
  }
  if (const QString cpu = CpuDescription(); !cpu.isEmpty()) {
    g_static_device.insert(QStringLiteral("cpu_description"), cpu);
  }

  RefreshRuntimeContext();

  SetContext(QStringLiteral("culture"),
             {{QStringLiteral("locale"), QLocale::system().name()},
              {QStringLiteral("timezone"), QString::fromUtf8(QTimeZone::systemTimeZoneId())}});

  SetContext(QStringLiteral("runtime"),
             {{QStringLiteral("name"), QStringLiteral("Qt")},
              {QStringLiteral("version"), QString::fromUtf8(qVersion())}});

  // CLI 特有维度：同一台机器上三个进程、两套环境、可能还有自定义数据根，
  // 事件里不带这些就没法还原现场。
  QVariantMap cli_context{{QStringLiteral("binary"), app_name},
                          {QStringLiteral("env"), cli_config::CurrentEnvId()},
                          {QStringLiteral("data_root"), app_paths::DataRoot()}};
  if (qEnvironmentVariableIsSet("DV_AGENT_SOCKET")) {
    cli_context.insert(QStringLiteral("agent_socket"),
                       QString::fromLocal8Bit(qgetenv("DV_AGENT_SOCKET")));
  }
  SetContext(QStringLiteral("cli"), cli_context);

  // tag 是 Issues 列表里可筛选/可切片的那一维，只镜像真正值得分组的几项。
  SetTag(QStringLiteral("binary"), app_name);
  SetTag(QStringLiteral("app_version"), app_version);
  SetTag(QStringLiteral("arch"), QSysInfo::currentCpuArchitecture());
  SetTag(QStringLiteral("qt_version"), QString::fromUtf8(qVersion()));
  SetTag(QStringLiteral("env"), cli_config::CurrentEnvId());
}

void RefreshRuntimeContext() {
  QVariantMap app_context{{QStringLiteral("app_name"), QCoreApplication::applicationName()},
                          {QStringLiteral("app_version"), g_app_version},
                          {QStringLiteral("app_arch"), QSysInfo::currentCpuArchitecture()},
                          {QStringLiteral("app_start_time"), g_app_start_time}};
  if (const qint64 app_memory = ProcessMemoryUsage(); app_memory > 0) {
    app_context.insert(QStringLiteral("app_memory"), app_memory);
  }
  SetContext(QStringLiteral("app"), app_context);

  QVariantMap device_context = g_static_device;
  struct sysinfo info {};
  if (sysinfo(&info) == 0) {
    // mem_unit 在大内存机器上不是 1，必须乘上去才是字节数。
    const qint64 unit = info.mem_unit > 0 ? static_cast<qint64>(info.mem_unit) : 1;
    device_context.insert(QStringLiteral("memory_size"), static_cast<qint64>(info.totalram) * unit);
    device_context.insert(QStringLiteral("free_memory"), static_cast<qint64>(info.freeram) * unit);
  }
  SetContext(QStringLiteral("device"), device_context);
}

}  // namespace telemetry
