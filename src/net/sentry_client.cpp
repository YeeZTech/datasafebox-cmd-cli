#include "sentry_client.h"

#include <cstdlib>
#include <string>

#include <sentry.h>

#include "db/database_path.h"

#ifndef DV_VERSION
#define DV_VERSION "unknown"
#endif

#ifndef SENTRY_DSN
#define SENTRY_DSN ""
#endif

namespace sentry_client {
namespace {

constexpr const char* kEventLogger = "dv.cli";
constexpr uint64_t kShutdownFlushTimeoutMs = 5000;

bool g_initialized = false;
bool g_init_attempted = false;
std::string g_init_error;
thread_local bool g_capture_in_progress = false;

std::string ResolveConfiguredDsn() {
  const char* test_dsn = std::getenv("DV_TEST_SENTRY_DSN");
  if (test_dsn) {
    return test_dsn;
  }
  return SENTRY_DSN;
}

std::string BuildReleaseName() { return std::string("dv@") + DV_VERSION; }

void SetError(std::string* error, const std::string& message) {
  if (error) {
    *error = message;
  }
}

const char* SeverityTag(Severity severity) {
  switch (severity) {
    case Severity::kWarning:
      return "warning";
    case Severity::kError:
      return "error";
  }
  return "error";
}

const char* SeverityLabel(Severity severity) {
  switch (severity) {
    case Severity::kWarning:
      return "WARNING";
    case Severity::kError:
      return "ERROR";
  }
  return "ERROR";
}

sentry_level_t ToSentryLevel(Severity severity) {
  switch (severity) {
    case Severity::kWarning:
      return SENTRY_LEVEL_WARNING;
    case Severity::kError:
      return SENTRY_LEVEL_ERROR;
  }
  return SENTRY_LEVEL_ERROR;
}

std::string BuildTaggedMessage(Severity severity, const std::string& message) {
  return "[" + std::string(SeverityLabel(severity)) + "] " + message;
}

}  // namespace

bool IsConfigured() { return !ResolveConfiguredDsn().empty(); }

bool InitIfConfigured(std::string* error) {
  SetError(error, "");
  if (!IsConfigured()) {
    return true;
  }
  if (g_initialized) {
    return true;
  }
  if (g_init_attempted) {
    SetError(error, g_init_error);
    return false;
  }

  const std::string cache_dir = database_path::GetSentryCacheDir();
  if (!database_path::EnsureDirectoryExists(cache_dir)) {
    g_init_attempted = true;
    g_init_error = "无法创建 Sentry 缓存目录: " + cache_dir;
    SetError(error, g_init_error);
    return false;
  }

  sentry_options_t* options = sentry_options_new();
  sentry_options_set_dsn(options, ResolveConfiguredDsn().c_str());
  sentry_options_set_release(options, BuildReleaseName().c_str());
  sentry_options_set_database_path(options, cache_dir.c_str());
  sentry_options_set_backend(options, NULL);

  g_init_attempted = true;
  if (sentry_init(options) != 0) {
    g_init_error = "Sentry 初始化失败";
    SetError(error, g_init_error);
    return false;
  }

  g_initialized = true;
  g_init_error.clear();
  return true;
}

bool CaptureMessage(Severity severity, const std::string& message) {
  if (message.empty() || g_capture_in_progress || !IsConfigured()) {
    return false;
  }
  if (!InitIfConfigured()) {
    return false;
  }

  const std::string tagged_message = BuildTaggedMessage(severity, message);
  g_capture_in_progress = true;

  sentry_value_t event =
      sentry_value_new_message_event(ToSentryLevel(severity), kEventLogger, tagged_message.c_str());
  sentry_value_t tags = sentry_value_new_object();
  sentry_value_set_by_key(tags, "severity", sentry_value_new_string(SeverityTag(severity)));
  sentry_value_set_by_key(event, "tags", tags);

  const sentry_uuid_t uuid = sentry_capture_event(event);
  g_capture_in_progress = false;
  return !sentry_uuid_is_nil(&uuid);
}

bool CaptureWarning(const std::string& message) {
  return CaptureMessage(Severity::kWarning, message);
}

bool CaptureError(const std::string& message) { return CaptureMessage(Severity::kError, message); }

void Shutdown() {
  if (g_initialized) {
    sentry_flush(kShutdownFlushTimeoutMs);
    sentry_close();
  }
  g_capture_in_progress = false;
  g_initialized = false;
  g_init_attempted = false;
  g_init_error.clear();
}

}  // namespace sentry_client
