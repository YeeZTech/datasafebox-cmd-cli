#include "database.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <utility>

#include <WCDB/WCDBCpp.h>

#include "database_path.h"
#include "utils/json_helper.h"
#include "utils/utils.h"

namespace {

using WCDB::BindParameter;
using WCDB::Column;
using WCDB::ColumnConstraint;
using WCDB::ColumnDef;
using WCDB::ColumnType;
using WCDB::CoreFunction;
using WCDB::Expression;
using WCDB::Handle;
using WCDB::Join;
using WCDB::LiteralValue;
using WCDB::Pragma;
using WCDB::QualifiedTable;
using WCDB::ResultColumns;
using WCDB::Statement;
using WCDB::StatementBegin;
using WCDB::StatementCommit;
using WCDB::StatementCreateTable;
using WCDB::StatementDelete;
using WCDB::StatementInsert;
using WCDB::StatementOperation;
using WCDB::StatementPragma;
using WCDB::StatementRollback;
using WCDB::StatementSelect;
using WCDB::StatementUpdate;
using WCDB::TableConstraint;
using WCDB::TableOrSubquery;
using WCDB::UnsafeStringView;
using WCDB::Upsert;

bool IsNullLiteral(const std::string& value) { return value == "null"; }

std::string NormalizeNullableText(const std::string& value) {
  return IsNullLiteral(value) ? "" : value;
}

std::string ToStdString(const UnsafeStringView& value) { return std::string(value); }

Column Col(const char* name) { return Column(name); }

Column Col(const char* table, const char* name) {
  Column column(name);
  column.table(table);
  return column;
}

std::string ColumnText(StatementOperation& stmt, int index) {
  return stmt.getType(index) == ColumnType::Null ? "" : ToStdString(stmt.getText(index));
}

User ReadUser(StatementOperation& stmt) {
  User user;
  user.username = ColumnText(stmt, 0);
  user.password = ColumnText(stmt, 1);
  user.created_at = ColumnText(stmt, 2);
  user.token = ColumnText(stmt, 3);
  user.refresh_token = ColumnText(stmt, 4);
  user.auth_user_id = ColumnText(stmt, 5);
  user.auth_user_name = ColumnText(stmt, 6);
  user.phone = ColumnText(stmt, 7);
  user.email = ColumnText(stmt, 8);
  user.avatar = ColumnText(stmt, 9);
  user.last_login_time = ColumnText(stmt, 10);
  user.is_set_password = stmt.getInteger(11) == 1;
  return user;
}

VisibleUser ReadVisibleUser(StatementOperation& stmt) {
  VisibleUser user;
  user.domain_code = ColumnText(stmt, 0);
  user.auth_user_id = ColumnText(stmt, 1);
  return user;
}

Domain ReadDomain(StatementOperation& stmt) {
  Domain domain;
  domain.domain_code = ColumnText(stmt, 0);
  domain.name = ColumnText(stmt, 1);
  domain.creator = ColumnText(stmt, 2);
  domain.status = ColumnText(stmt, 3);
  domain.payer = ColumnText(stmt, 4);
  domain.description = ColumnText(stmt, 5);
  domain.public_key = ColumnText(stmt, 6);
  domain.private_key = ColumnText(stmt, 7);
  domain.created_at = ColumnText(stmt, 8);
  domain.updated_at = ColumnText(stmt, 9);
  return domain;
}

void PopulateWhitelist(DomainInstance& instance) {
  instance.whitelist.clear();
  if (instance.acl.empty()) {
    return;
  }

  auto items = json_helper::ParseJsonArray(instance.acl);
  for (const auto& item : items) {
    auto it = item.find("file_path");
    if (it != item.end() && !it->second.empty()) {
      instance.whitelist.push_back(it->second);
    }
  }
}

DomainInstance ReadDomainInstance(StatementOperation& stmt) {
  DomainInstance instance;
  instance.instance_code = ColumnText(stmt, 0);
  instance.domain_code = ColumnText(stmt, 1);
  instance.status = ColumnText(stmt, 2);
  instance.name = ColumnText(stmt, 3);
  instance.creator = ColumnText(stmt, 4);
  instance.disk_partition = ColumnText(stmt, 5);
  instance.created_at = ColumnText(stmt, 6);
  instance.volume_id = ColumnText(stmt, 7);
  instance.volume_size = stmt.getInteger(8);
  instance.auth_file = ColumnText(stmt, 9);
  instance.acl = ColumnText(stmt, 10);
  instance.extra = ColumnText(stmt, 11);
  PopulateWhitelist(instance);
  return instance;
}

Audit ReadAudit(StatementOperation& stmt) {
  Audit audit;
  audit.apply_code = ColumnText(stmt, 0);
  audit.apply_type = static_cast<int>(stmt.getInteger(1));
  audit.instance_code = ColumnText(stmt, 2);
  audit.domain_code = ColumnText(stmt, 3);
  audit.applicant = ColumnText(stmt, 4);
  audit.file_count = static_cast<int>(stmt.getInteger(5));
  audit.total_file_size = stmt.getInteger(6);
  audit.status = ColumnText(stmt, 7);
  audit.apply_time = ColumnText(stmt, 8);
  audit.reason = ColumnText(stmt, 9);
  std::string file_paths = ColumnText(stmt, 10);
  if (!file_paths.empty()) {
    audit.file_items = json_helper::JsonArrayToFileItems(file_paths);
  }
  return audit;
}

Message ReadMessage(StatementOperation& stmt) {
  Message msg;
  msg.recipient = ColumnText(stmt, 0);
  msg.message_code = ColumnText(stmt, 1);
  msg.content = ColumnText(stmt, 2);
  msg.read = stmt.getInteger(3) == 1;
  msg.created_at = ColumnText(stmt, 4);
  msg.extra_info = ColumnText(stmt, 5);
  return msg;
}

ResultColumns UserResultColumns() {
  return ResultColumns{Col("username"),       Col("password"),        Col("created_at"),
                       Col("token"),          Col("refresh_token"),   Col("auth_user_id"),
                       Col("auth_user_name"), Col("phone"),           Col("email"),
                       Col("avatar"),         Col("last_login_time"), Col("is_set_password")};
}

ResultColumns VisibleUserResultColumns() {
  return ResultColumns{Col("domain_code"), Col("auth_user_id")};
}

ResultColumns DomainResultColumns() {
  return ResultColumns{Col("domain_code"), Col("name"),        Col("creator"),
                       Col("status"),      Col("payer"),       Col("description"),
                       Col("public_key"),  Col("private_key"), Col("created_at"),
                       Col("updated_at")};
}

ResultColumns DomainInstanceResultColumns() {
  return ResultColumns{Col("instance_code"), Col("domain_code"), Col("status"),
                       Col("name"),          Col("creator"),     Col("disk_partition"),
                       Col("created_at"),    Col("volumn_id"),   Col("volumn_size"),
                       Col("auth_file"),     Col("acl"),         Col("extra")};
}

ResultColumns AuditResultColumns() {
  return ResultColumns{Col("apply_code"),      Col("apply_type"), Col("instance_code"),
                       Col("domain_code"),     Col("applicant"),  Col("file_count"),
                       Col("total_file_size"), Col("status"),     Col("apply_time"),
                       Col("reason"),          Col("file_paths")};
}

ResultColumns MessageResultColumns() {
  return ResultColumns{Col("recipient"), Col("message_code"), Col("content"),
                       Col("read"),      Col("created_at"),   Col("extra_info")};
}

Expression CoalescedUpdatedAt() {
  return CoreFunction::coalesce({Col("updated_at"), Col("created_at")});
}

class ScopedHandle {
 public:
  explicit ScopedHandle(WCDB::Database& database) : handle_(database.getHandle()) {}
  ~ScopedHandle() { handle_.invalidate(); }

  Handle& get() { return handle_; }

 private:
  Handle handle_;
};

template <typename Binder>
bool ExecutePrepared(Handle& handle, const Statement& statement, Binder&& binder) {
  if (!handle.prepare(statement)) {
    return false;
  }
  binder(handle);
  bool ok = handle.step();
  if (handle.isPrepared()) {
    handle.finalize();
  }
  return ok;
}

bool ExecutePrepared(Handle& handle, const Statement& statement) {
  return ExecutePrepared(handle, statement, [](Handle&) {});
}

template <typename Binder, typename RowHandler>
bool QueryRows(Handle& handle, const Statement& statement, Binder&& binder,
               RowHandler&& row_handler) {
  if (!handle.prepare(statement)) {
    return false;
  }
  binder(handle);
  bool ok = true;
  while ((ok = handle.step()) && !handle.done()) {
    row_handler(handle);
  }
  if (handle.isPrepared()) {
    handle.finalize();
  }
  return ok;
}

template <typename RowHandler>
bool QueryRows(Handle& handle, const Statement& statement, RowHandler&& row_handler) {
  return QueryRows(
      handle, statement, [](Handle&) {}, std::forward<RowHandler>(row_handler));
}

StatementInsert MakeVisibleUserInsertStatement() {
  Upsert upsert;
  upsert.onConflict()
      .indexed(Col("domain_code").asIndex())
      .indexed(Col("auth_user_id").asIndex())
      .doNothing();

  StatementInsert statement;
  statement.insertIntoTable("visible_user")
      .columns({Col("domain_code"), Col("auth_user_id")})
      .values({BindParameter(1), BindParameter(2)})
      .upsert(upsert);
  return statement;
}

StatementInsert MakeDomainUpsertStatement() {
  Upsert upsert;
  upsert.onConflict()
      .indexed(Col("domain_code").asIndex())
      .doUpdate()
      .set(Col("name"))
      .to(Col("excluded", "name"))
      .set(Col("creator"))
      .to(Col("excluded", "creator"))
      .set(Col("status"))
      .to(Col("excluded", "status"))
      .set(Col("payer"))
      .to(Col("excluded", "payer"))
      .set(Col("description"))
      .to(Col("excluded", "description"))
      .set(Col("public_key"))
      .to(Col("excluded", "public_key"))
      .set(Col("private_key"))
      .to(Col("excluded", "private_key"))
      .set(Col("created_at"))
      .to(Col("excluded", "created_at"))
      .set(Col("updated_at"))
      .to(Col("excluded", "updated_at"));

  StatementInsert statement;
  statement.insertIntoTable("domain")
      .columns({Col("domain_code"), Col("name"), Col("creator"), Col("status"), Col("payer"),
                Col("description"), Col("public_key"), Col("private_key"), Col("created_at"),
                Col("updated_at")})
      .values({BindParameter(1), BindParameter(2), BindParameter(3), BindParameter(4),
               BindParameter(5), BindParameter(6), BindParameter(7), BindParameter(8),
               BindParameter(9), BindParameter(10)})
      .upsert(upsert);
  return statement;
}

StatementInsert MakeUserUpsertStatement() {
  Upsert upsert;
  upsert.onConflict()
      .indexed(Col("auth_user_id").asIndex())
      .doUpdate()
      .set(Col("username"))
      .to(Col("excluded", "username"))
      .set(Col("password"))
      .to(Col("excluded", "password"))
      .set(Col("token"))
      .to(Col("excluded", "token"))
      .set(Col("refresh_token"))
      .to(Col("excluded", "refresh_token"))
      .set(Col("auth_user_name"))
      .to(Col("excluded", "auth_user_name"))
      .set(Col("phone"))
      .to(Col("excluded", "phone"))
      .set(Col("email"))
      .to(Col("excluded", "email"))
      .set(Col("avatar"))
      .to(Col("excluded", "avatar"))
      .set(Col("last_login_time"))
      .to(Col("excluded", "last_login_time"))
      .set(Col("is_set_password"))
      .to(Col("excluded", "is_set_password"))
      .set(Col("updated_at"))
      .to(Col("excluded", "updated_at"));

  StatementInsert statement;
  statement.insertIntoTable("user")
      .columns({Col("username"), Col("password"), Col("created_at"), Col("token"),
                Col("refresh_token"), Col("auth_user_id"), Col("auth_user_name"), Col("phone"),
                Col("email"), Col("avatar"), Col("last_login_time"), Col("is_set_password"),
                Col("updated_at")})
      .values({BindParameter(1), BindParameter(2), BindParameter(3), BindParameter(4),
               BindParameter(5), BindParameter(6), BindParameter(7), BindParameter(8),
               BindParameter(9), BindParameter(10), BindParameter(11), BindParameter(12),
               BindParameter(13)})
      .upsert(upsert);
  return statement;
}

StatementInsert MakeDomainInstanceUpsertStatement() {
  Upsert upsert;
  upsert.onConflict()
      .indexed(Col("instance_code").asIndex())
      .doUpdate()
      .set(Col("domain_code"))
      .to(Col("excluded", "domain_code"))
      .set(Col("status"))
      .to(Col("excluded", "status"))
      .set(Col("name"))
      .to(Col("excluded", "name"))
      .set(Col("creator"))
      .to(Col("excluded", "creator"))
      .set(Col("disk_partition"))
      .to(Col("excluded", "disk_partition"))
      .set(Col("created_at"))
      .to(Col("excluded", "created_at"))
      .set(Col("volumn_id"))
      .to(Col("excluded", "volumn_id"))
      .set(Col("volumn_size"))
      .to(Col("excluded", "volumn_size"))
      .set(Col("auth_file"))
      .to(Col("excluded", "auth_file"))
      .set(Col("acl"))
      .to(Col("excluded", "acl"))
      .set(Col("extra"))
      .to(Col("excluded", "extra"));

  StatementInsert statement;
  statement.insertIntoTable("instance")
      .columns({Col("instance_code"), Col("domain_code"), Col("status"), Col("name"),
                Col("creator"), Col("disk_partition"), Col("created_at"), Col("volumn_id"),
                Col("volumn_size"), Col("auth_file"), Col("acl"), Col("extra")})
      .values({BindParameter(1), BindParameter(2), BindParameter(3), BindParameter(4),
               BindParameter(5), BindParameter(6), BindParameter(7), BindParameter(8),
               BindParameter(9), BindParameter(10), BindParameter(11), BindParameter(12)})
      .upsert(upsert);
  return statement;
}

StatementInsert MakeAuditUpsertStatement() {
  Upsert upsert;
  upsert.onConflict()
      .indexed(Col("apply_code").asIndex())
      .doUpdate()
      .set(Col("apply_type"))
      .to(Col("excluded", "apply_type"))
      .set(Col("instance_code"))
      .to(Col("excluded", "instance_code"))
      .set(Col("domain_code"))
      .to(Col("excluded", "domain_code"))
      .set(Col("applicant"))
      .to(Col("excluded", "applicant"))
      .set(Col("file_count"))
      .to(Col("excluded", "file_count"))
      .set(Col("total_file_size"))
      .to(Col("excluded", "total_file_size"))
      .set(Col("status"))
      .to(Col("excluded", "status"))
      .set(Col("apply_time"))
      .to(Col("excluded", "apply_time"))
      .set(Col("reason"))
      .to(Col("excluded", "reason"))
      .set(Col("file_paths"))
      .to(Col("excluded", "file_paths"));

  StatementInsert statement;
  statement.insertIntoTable("audit")
      .columns({Col("apply_code"), Col("apply_type"), Col("instance_code"), Col("domain_code"),
                Col("applicant"), Col("file_count"), Col("total_file_size"), Col("status"),
                Col("apply_time"), Col("reason"), Col("file_paths")})
      .values({BindParameter(1), BindParameter(2), BindParameter(3), BindParameter(4),
               BindParameter(5), BindParameter(6), BindParameter(7), BindParameter(8),
               BindParameter(9), BindParameter(10), BindParameter(11)})
      .upsert(upsert);
  return statement;
}

StatementInsert MakeMessageUpsertStatement() {
  Upsert upsert;
  upsert.onConflict()
      .indexed(Col("message_code").asIndex())
      .doUpdate()
      .set(Col("recipient"))
      .to(Col("excluded", "recipient"))
      .set(Col("content"))
      .to(Col("excluded", "content"))
      .set(Col("read"))
      .to(Col("excluded", "read"))
      .set(Col("created_at"))
      .to(Col("excluded", "created_at"))
      .set(Col("extra_info"))
      .to(Col("excluded", "extra_info"));

  StatementInsert statement;
  statement.insertIntoTable("message")
      .columns({Col("recipient"), Col("message_code"), Col("content"), Col("read"),
                Col("created_at"), Col("extra_info")})
      .values({BindParameter(1), BindParameter(2), BindParameter(3), BindParameter(4),
               BindParameter(5), BindParameter(6)})
      .upsert(upsert);
  return statement;
}

StatementCreateTable MakeCreateDomainTableStatement() {
  StatementCreateTable statement;
  statement.createTable("domain")
      .ifNotExists()
      .define(ColumnDef("id", ColumnType::Integer)
                  .constraint(ColumnConstraint().primaryKey().autoIncrement()))
      .define(ColumnDef("domain_code", ColumnType::Text)
                  .constraint(ColumnConstraint().notNull().unique()))
      .define(ColumnDef("name", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("creator", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("status", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("payer", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("description", ColumnType::Text))
      .define(ColumnDef("public_key", ColumnType::Text)
                  .constraint(ColumnConstraint().notNull().unique()))
      .define(ColumnDef("private_key", ColumnType::Text))
      .define(ColumnDef("created_at", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("updated_at", ColumnType::Text).constraint(ColumnConstraint().notNull()));
  return statement;
}

StatementCreateTable MakeCreateVisibleUserTableStatement() {
  StatementCreateTable statement;
  statement.createTable("visible_user")
      .ifNotExists()
      .define(ColumnDef("id", ColumnType::Integer)
                  .constraint(ColumnConstraint().primaryKey().autoIncrement()))
      .define(ColumnDef("domain_code", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("auth_user_id", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .constraint(TableConstraint()
                      .unique()
                      .indexed(Col("domain_code").asIndex())
                      .indexed(Col("auth_user_id").asIndex()));
  return statement;
}

StatementCreateTable MakeCreateInstanceTableStatement() {
  StatementCreateTable statement;
  statement.createTable("instance")
      .ifNotExists()
      .define(ColumnDef("id", ColumnType::Integer)
                  .constraint(ColumnConstraint().primaryKey().autoIncrement()))
      .define(ColumnDef("instance_code", ColumnType::Text)
                  .constraint(ColumnConstraint().notNull().unique()))
      .define(ColumnDef("domain_code", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("status", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("name", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("creator", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("disk_partition", ColumnType::Text))
      .define(ColumnDef("created_at", ColumnType::Text))
      .define(ColumnDef("volumn_id", ColumnType::Text))
      .define(ColumnDef("volumn_size", ColumnType::Integer))
      .define(ColumnDef("auth_file", ColumnType::Text))
      .define(ColumnDef("acl", ColumnType::Text))
      .define(ColumnDef("extra", ColumnType::Text));
  return statement;
}

StatementCreateTable MakeCreateUserTableStatement() {
  StatementCreateTable statement;
  statement.createTable("user")
      .ifNotExists()
      .define(ColumnDef("id", ColumnType::Integer)
                  .constraint(ColumnConstraint().primaryKey().autoIncrement()))
      .define(ColumnDef("username", ColumnType::Text))
      .define(ColumnDef("password", ColumnType::Text))
      .define(ColumnDef("created_at", ColumnType::Text)
                  .constraint(ColumnConstraint().default_(LiteralValue::currentTimestamp())))
      .define(ColumnDef("token", ColumnType::Text))
      .define(ColumnDef("refresh_token", ColumnType::Text))
      .define(ColumnDef("auth_user_id", ColumnType::Text)
                  .constraint(ColumnConstraint().notNull().unique()))
      .define(ColumnDef("auth_user_name", ColumnType::Text))
      .define(ColumnDef("phone", ColumnType::Text))
      .define(ColumnDef("email", ColumnType::Text))
      .define(ColumnDef("avatar", ColumnType::Text))
      .define(ColumnDef("last_login_time", ColumnType::Text))
      .define(ColumnDef("is_set_password", ColumnType::Integer)
                  .constraint(ColumnConstraint().default_(0)))
      .define(ColumnDef("updated_at", ColumnType::Text));
  return statement;
}

StatementCreateTable MakeCreateAuditTableStatement() {
  StatementCreateTable statement;
  statement.createTable("audit")
      .ifNotExists()
      .define(ColumnDef("id", ColumnType::Integer)
                  .constraint(ColumnConstraint().primaryKey().autoIncrement()))
      .define(ColumnDef("apply_code", ColumnType::Text)
                  .constraint(ColumnConstraint().notNull().unique()))
      .define(ColumnDef("apply_type", ColumnType::Integer).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("instance_code", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("domain_code", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("applicant", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("file_count", ColumnType::Integer).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("total_file_size", ColumnType::Integer)
                  .constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("status", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("apply_time", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("reason", ColumnType::Text))
      .define(ColumnDef("file_paths", ColumnType::Text).constraint(ColumnConstraint().notNull()));
  return statement;
}

StatementCreateTable MakeCreateMessageTableStatement() {
  StatementCreateTable statement;
  statement.createTable("message")
      .ifNotExists()
      .define(ColumnDef("id", ColumnType::Integer)
                  .constraint(ColumnConstraint().primaryKey().autoIncrement()))
      .define(ColumnDef("recipient", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("message_code", ColumnType::Text)
                  .constraint(ColumnConstraint().notNull().unique()))
      .define(ColumnDef("content", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("read", ColumnType::Integer)
                  .constraint(ColumnConstraint().notNull().default_(0)))
      .define(ColumnDef("created_at", ColumnType::Text).constraint(ColumnConstraint().notNull()))
      .define(ColumnDef("extra_info", ColumnType::Text));
  return statement;
}

std::vector<VisibleUser> LoadVisibleUsers(WCDB::Database& database,
                                          const std::string& domain_code) {
  std::vector<VisibleUser> visible_users;

  StatementSelect statement;
  statement.select(VisibleUserResultColumns())
      .from("visible_user")
      .where(Col("domain_code") == BindParameter(1));

  ScopedHandle scoped_handle(database);
  QueryRows(
      scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(domain_code, 1); },
      [&](Handle& handle) { visible_users.push_back(ReadVisibleUser(handle)); });
  return visible_users;
}

bool IsSafeIdentifier(const std::string& name) {
  if (name.empty()) return false;
  auto is_alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  auto is_digit = [](char c) { return (c >= '0' && c <= '9'); };
  if (!(is_alpha(name.front()) || name.front() == '_')) return false;
  for (char c : name) {
    if (!(is_alpha(c) || is_digit(c) || c == '_')) return false;
  }
  return true;
}

std::string ColumnValueAsString(StatementOperation& stmt, int index) {
  switch (stmt.getType(index)) {
    case ColumnType::Null:
      return "NULL";
    case ColumnType::Integer:
      return std::to_string(static_cast<long long>(stmt.getInteger(index)));
    case ColumnType::Float: {
      std::ostringstream oss;
      oss << stmt.getDouble(index);
      return oss.str();
    }
    case ColumnType::BLOB:
      return "<BLOB " + std::to_string(stmt.getBLOB(index).size()) + " bytes>";
    case ColumnType::Text:
    default:
      return ToStdString(stmt.getText(index));
  }
}

}  // namespace

class Database::Impl {
 public:
  std::unique_ptr<WCDB::Database> database;
  std::string current_db_path;
};

Database& Database::GetInstance() {
  static Database instance;
  return instance;
}

Database::Database() : impl_(std::make_unique<Impl>()), is_open_(false) {}

Database::~Database() { Close(); }

bool Database::Open() {
  return OpenAtPath(database_path::GetDatabasePath(), database_path::GetDatabaseDir(),
                    database_path::GetDatabaseInfoPath());
}

bool Database::OpenForAuthUserId(const std::string& auth_user_id) {
  if (auth_user_id.empty()) {
    return false;
  }

  return OpenAtPath(database_path::GetDatabasePathForAuthUserId(auth_user_id),
                    database_path::GetDatabaseDirForAuthUserId(auth_user_id),
                    database_path::GetDatabaseInfoPathForAuthUserId(auth_user_id));
}

bool Database::OpenAtPath(const std::string& db_path, const std::string& db_dir,
                          const std::string& info_path) {
  if (is_open_ && impl_ && impl_->database && impl_->current_db_path == db_path) {
    return true;
  }

  if (is_open_) {
    Close();
  }

  if (!database_path::EnsureDirectoryExists(db_dir)) {
    return false;
  }

  {
    std::ifstream info_file(info_path);
    if (!info_file.is_open()) {
      std::ofstream out(info_path);
      if (out.is_open()) {
        out << "[General]\n";
        out << "Name=SecurityDomainsDB\n";
        out << "Version=1.0\n";
        out << "Description=SecurityDomains Data Storage\n";
        out << "EstimatedSize=5242880\n";
        out << "Driver=QSQLITE\n";
        out.close();
      }
    }
  }

  impl_->database = std::make_unique<WCDB::Database>(db_path);
  impl_->database->setConfig(
      "busy_timeout",
      [](Handle& handle) {
        return handle.execute(
            StatementPragma().pragma(Pragma::busyTimeout()).to(LiteralValue(5000)));
      },
      nullptr, WCDB::Database::Priority::High);

  if (!impl_->database->canOpen()) {
    impl_->database.reset();
    return false;
  }

  impl_->current_db_path = db_path;
  is_open_ = true;
  if (!InitTables()) {
    Close();
    return false;
  }
  return true;
}

void Database::Close() {
  if (impl_ && impl_->database) {
    impl_->database->close();
    impl_->database.reset();
  }
  if (impl_) {
    impl_->current_db_path.clear();
  }
  is_open_ = false;
}

bool Database::IsOpen() const { return is_open_; }

bool Database::InitTables() {
  if (!is_open_ || !impl_ || !impl_->database) {
    return false;
  }

  ScopedHandle scoped_handle(*impl_->database);
  Handle& handle = scoped_handle.get();
  if (!handle.execute(StatementBegin().beginImmediate())) {
    return false;
  }

  bool ok = handle.execute(MakeCreateDomainTableStatement()) &&
            handle.execute(MakeCreateVisibleUserTableStatement()) &&
            handle.execute(MakeCreateInstanceTableStatement()) &&
            handle.execute(MakeCreateUserTableStatement()) &&
            handle.execute(MakeCreateAuditTableStatement()) &&
            handle.execute(MakeCreateMessageTableStatement()) &&
            handle.execute(StatementCommit().commit());

  if (!ok) {
    handle.execute(StatementRollback().rollback());
    return false;
  }

  return true;
}

bool Database::RegisterUser(const std::string& username, const std::string& password) {
  if (!is_open_ || username.empty()) return false;

  User user;
  user.username = username;
  user.password = password;
  user.auth_user_id = username;
  user.auth_user_name = username;
  return UpsertUserByAuthUserId(user);
}

std::unique_ptr<User> Database::LoginUser(const std::string& username,
                                          const std::string& password) {
  if (!is_open_) return nullptr;

  StatementSelect statement;
  statement.select(UserResultColumns())
      .from("user")
      .where((Col("username") == BindParameter(1)) && (Col("password") == BindParameter(2)))
      .limit(1);

  std::unique_ptr<User> user;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        handle.bindText(username, 1);
        handle.bindText(password, 2);
      },
      [&](Handle& handle) { user = std::make_unique<User>(ReadUser(handle)); });
  return user;
}

std::unique_ptr<User> Database::GetUserByUsername(const std::string& username) {
  if (!is_open_) return nullptr;

  StatementSelect statement;
  statement.select(UserResultColumns())
      .from("user")
      .where(Col("username") == BindParameter(1))
      .order(CoalescedUpdatedAt().asDescOrder())
      .order(Col("created_at").asDescOrder())
      .order(Col("username").asDescOrder())
      .limit(1);

  std::unique_ptr<User> user;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(username, 1); },
      [&](Handle& handle) { user = std::make_unique<User>(ReadUser(handle)); });
  return user;
}

std::unique_ptr<User> Database::GetUserByAuthUserId(const std::string& auth_user_id) {
  if (!is_open_ || auth_user_id.empty()) return nullptr;

  StatementSelect statement;
  statement.select(UserResultColumns())
      .from("user")
      .where(Col("auth_user_id") == BindParameter(1))
      .order(CoalescedUpdatedAt().asDescOrder())
      .order(Col("created_at").asDescOrder())
      .order(Col("auth_user_id").asDescOrder())
      .limit(1);

  std::unique_ptr<User> user;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(auth_user_id, 1); },
      [&](Handle& handle) { user = std::make_unique<User>(ReadUser(handle)); });
  return user;
}

std::vector<User> Database::FindUsersByName(const std::string& name) {
  std::vector<User> users;
  if (!is_open_ || name.empty()) return users;

  Expression auth_user_name =
      CoreFunction::lower(CoreFunction::coalesce({Col("auth_user_name"), LiteralValue("")}));
  Expression username_expr =
      CoreFunction::lower(CoreFunction::coalesce({Col("username"), LiteralValue("")}));

  StatementSelect statement;
  statement.select(UserResultColumns())
      .from("user")
      .where((auth_user_name == CoreFunction::lower(BindParameter(1))) ||
             (username_expr == CoreFunction::lower(BindParameter(2))))
      .order(CoalescedUpdatedAt().asDescOrder())
      .order(Col("created_at").asDescOrder())
      .order(Col("auth_user_id").asDescOrder());

  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        handle.bindText(name, 1);
        handle.bindText(name, 2);
      },
      [&](Handle& handle) { users.push_back(ReadUser(handle)); });
  return users;
}

bool Database::UserExists(const std::string& username) {
  if (!is_open_) return false;

  StatementSelect statement;
  statement.select({LiteralValue(1)})
      .from("user")
      .where(CoreFunction::lower(Col("username")) == CoreFunction::lower(BindParameter(1)))
      .limit(1);

  bool exists = false;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(username, 1); },
      [&](Handle&) { exists = true; });
  return exists;
}

bool Database::UpdateUserTokens(const std::string& username, const std::string& token,
                                const std::string& refresh_token) {
  auto user = GetUserByUsername(username);
  if (!user || user->auth_user_id.empty()) return false;
  return UpdateUserTokensByAuthUserId(user->auth_user_id, token, refresh_token);
}

bool Database::UpdateUserTokensByAuthUserId(const std::string& auth_user_id,
                                            const std::string& token,
                                            const std::string& refresh_token) {
  if (!is_open_ || auth_user_id.empty()) return false;

  StatementUpdate statement;
  statement.update(QualifiedTable("user"))
      .set({Col("token")})
      .to(BindParameter(1))
      .set({Col("refresh_token")})
      .to(BindParameter(2))
      .set({Col("updated_at")})
      .to(BindParameter(3))
      .where(Col("auth_user_id") == BindParameter(4));

  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), statement, [&](Handle& handle) {
    handle.bindText(token, 1);
    handle.bindText(refresh_token, 2);
    handle.bindText(utils::GetCurrentTimestamp(), 3);
    handle.bindText(auth_user_id, 4);
  });
}

bool Database::UpdateUserInfo(const std::string& username, const User& user) {
  if (!is_open_) return false;

  User merged = user;
  if (merged.auth_user_id.empty()) {
    auto existing = GetUserByUsername(username);
    if (!existing || existing->auth_user_id.empty()) return false;
    merged.auth_user_id = existing->auth_user_id;
    if (merged.username.empty()) merged.username = existing->username;
    if (merged.password.empty()) merged.password = existing->password;
  }
  return UpsertUserByAuthUserId(merged);
}

bool Database::UpsertUserByAuthUserId(const User& user) {
  if (!is_open_ || user.auth_user_id.empty()) return false;

  User merged = user;
  auto existing = GetUserByAuthUserId(user.auth_user_id);
  if (existing) {
    if (merged.username.empty()) merged.username = existing->username;
    if (merged.password.empty()) merged.password = existing->password;
    if (merged.created_at.empty()) merged.created_at = existing->created_at;
    if (merged.token.empty()) merged.token = existing->token;
    if (merged.refresh_token.empty()) merged.refresh_token = existing->refresh_token;
    if (merged.auth_user_name.empty()) merged.auth_user_name = existing->auth_user_name;
    if (merged.phone.empty()) merged.phone = existing->phone;
    if (merged.email.empty()) merged.email = existing->email;
    if (merged.avatar.empty()) merged.avatar = existing->avatar;
    if (merged.last_login_time.empty()) merged.last_login_time = existing->last_login_time;
    if (!merged.is_set_password) merged.is_set_password = existing->is_set_password;
  }

  std::string created_at =
      merged.created_at.empty() ? utils::GetCurrentTimestamp() : merged.created_at;
  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), MakeUserUpsertStatement(), [&](Handle& handle) {
    handle.bindText(merged.username, 1);
    handle.bindText(merged.password, 2);
    handle.bindText(created_at, 3);
    handle.bindText(merged.token, 4);
    handle.bindText(merged.refresh_token, 5);
    handle.bindText(merged.auth_user_id, 6);
    handle.bindText(merged.auth_user_name, 7);
    handle.bindText(merged.phone, 8);
    handle.bindText(merged.email, 9);
    handle.bindText(merged.avatar, 10);
    handle.bindText(merged.last_login_time, 11);
    handle.bindInteger(merged.is_set_password ? 1 : 0, 12);
    handle.bindText(utils::GetCurrentTimestamp(), 13);
  });
}

std::string Database::ResolveUserDisplayName(const std::string& auth_user_id) {
  if (auth_user_id.empty()) {
    return "";
  }

  auto user = GetUserByAuthUserId(auth_user_id);
  if (user && !user->auth_user_name.empty()) {
    return user->auth_user_name;
  }
  return auth_user_id;
}

bool Database::SaveSession(const std::string& username) {
  std::string session_path = database_path::GetSessionPath();
  std::string session_dir = session_path.substr(0, session_path.find_last_of("/\\"));

  database_path::EnsureDirectoryExists(session_dir);

  std::ofstream file(session_path);
  if (!file.is_open()) return false;

  file << username;
  file.close();
  return true;
}

std::string Database::LoadSession() {
  std::string session_path = database_path::GetSessionPath();
  std::ifstream file(session_path);
  if (!file.is_open()) return "";

  std::string username;
  std::getline(file, username);
  file.close();
  return username;
}

bool Database::ClearSession() {
  std::string session_path = database_path::GetSessionPath();
  return std::remove(session_path.c_str()) == 0 || errno == ENOENT;
}

bool Database::ReplaceVisibleUsers(const std::string& domain_code,
                                   const std::vector<VisibleUser>& visible_users,
                                   bool allow_partial) {
  if (!is_open_) return false;

  StatementDelete delete_statement;
  delete_statement.deleteFrom(QualifiedTable("visible_user"))
      .where(Col("domain_code") == BindParameter(1));

  ScopedHandle scoped_handle(*impl_->database);
  Handle& handle = scoped_handle.get();
  if (!ExecutePrepared(handle, delete_statement,
                       [&](Handle& stmt) { stmt.bindText(domain_code, 1); })) {
    return false;
  }

  StatementInsert insert_statement = MakeVisibleUserInsertStatement();
  for (const auto& visible_user : visible_users) {
    std::string visible_domain_code =
        visible_user.domain_code.empty() ? domain_code : visible_user.domain_code;
    if (visible_domain_code != domain_code) {
      continue;
    }
    if (!allow_partial && visible_user.auth_user_id.empty()) {
      continue;
    }

    if (!ExecutePrepared(handle, insert_statement, [&](Handle& stmt) {
          stmt.bindText(domain_code, 1);
          stmt.bindText(visible_user.auth_user_id, 2);
        })) {
      return false;
    }
  }

  return true;
}

bool Database::AddDomain(const Domain& domain) {
  if (!is_open_) return false;
  if (domain.domain_code.empty() || domain.name.empty() || domain.creator.empty() ||
      domain.status.empty() || domain.payer.empty() || domain.public_key.empty() ||
      domain.created_at.empty() || domain.updated_at.empty()) {
    return false;
  }

  ScopedHandle scoped_handle(*impl_->database);
  if (!ExecutePrepared(scoped_handle.get(), MakeDomainUpsertStatement(), [&](Handle& handle) {
        handle.bindText(domain.domain_code, 1);
        handle.bindText(domain.name, 2);
        handle.bindText(domain.creator, 3);
        handle.bindText(domain.status, 4);
        handle.bindText(domain.payer, 5);
        handle.bindText(domain.description, 6);
        handle.bindText(domain.public_key, 7);
        handle.bindText(domain.private_key, 8);
        handle.bindText(domain.created_at, 9);
        handle.bindText(domain.updated_at, 10);
      })) {
    return false;
  }

  return ReplaceVisibleUsers(domain.domain_code, domain.visible_users, false);
}

bool Database::UpsertDomainCache(const Domain& domain) {
  if (!is_open_ || domain.domain_code.empty()) {
    return false;
  }

  ScopedHandle scoped_handle(*impl_->database);
  if (!ExecutePrepared(scoped_handle.get(), MakeDomainUpsertStatement(), [&](Handle& handle) {
        handle.bindText(domain.domain_code, 1);
        handle.bindText(domain.name, 2);
        handle.bindText(domain.creator, 3);
        handle.bindText(domain.status, 4);
        handle.bindText(domain.payer, 5);
        handle.bindText(domain.description, 6);
        handle.bindText(domain.public_key, 7);
        handle.bindText(domain.private_key, 8);
        handle.bindText(domain.created_at, 9);
        handle.bindText(domain.updated_at, 10);
      })) {
    return false;
  }

  return ReplaceVisibleUsers(domain.domain_code, domain.visible_users, true);
}

bool Database::DomainNameExists(const std::string& name) {
  if (!is_open_ || name.empty()) return false;

  StatementSelect statement;
  statement.select({LiteralValue(1)})
      .from("domain")
      .where(Col("name") == BindParameter(1))
      .limit(1);

  bool exists = false;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(name, 1); },
      [&](Handle&) { exists = true; });
  return exists;
}

bool Database::UpdateDomain(const std::string& identifier, const Domain& domain) {
  if (!is_open_) return false;

  auto existing = FindDomainByIdentifier(identifier);
  if (!existing || existing->domain_code.empty() || domain.domain_code.empty() ||
      domain.name.empty() || domain.creator.empty() || domain.status.empty() ||
      domain.payer.empty() || domain.public_key.empty()) {
    return false;
  }

  StatementUpdate update_domain;
  update_domain.update(QualifiedTable("domain"))
      .set({Col("domain_code")})
      .to(BindParameter(1))
      .set({Col("name")})
      .to(BindParameter(2))
      .set({Col("creator")})
      .to(BindParameter(3))
      .set({Col("status")})
      .to(BindParameter(4))
      .set({Col("payer")})
      .to(BindParameter(5))
      .set({Col("description")})
      .to(BindParameter(6))
      .set({Col("public_key")})
      .to(BindParameter(7))
      .set({Col("private_key")})
      .to(BindParameter(8))
      .set({Col("created_at")})
      .to(BindParameter(9))
      .set({Col("updated_at")})
      .to(BindParameter(10))
      .where(Col("domain_code") == BindParameter(11));

  ScopedHandle scoped_handle(*impl_->database);
  Handle& handle = scoped_handle.get();
  if (!ExecutePrepared(handle, update_domain, [&](Handle& stmt) {
        stmt.bindText(domain.domain_code, 1);
        stmt.bindText(domain.name, 2);
        stmt.bindText(domain.creator, 3);
        stmt.bindText(domain.status, 4);
        stmt.bindText(domain.payer, 5);
        stmt.bindText(domain.description, 6);
        stmt.bindText(domain.public_key, 7);
        stmt.bindText(domain.private_key, 8);
        stmt.bindText(domain.created_at, 9);
        stmt.bindText(utils::GetCurrentTimestamp(), 10);
        stmt.bindText(existing->domain_code, 11);
      })) {
    return false;
  }

  if (existing->domain_code != domain.domain_code) {
    StatementUpdate update_instances;
    update_instances.update(QualifiedTable("instance"))
        .set({Col("domain_code")})
        .to(BindParameter(1))
        .where(Col("domain_code") == BindParameter(2));

    if (!ExecutePrepared(handle, update_instances, [&](Handle& stmt) {
          stmt.bindText(domain.domain_code, 1);
          stmt.bindText(existing->domain_code, 2);
        })) {
      return false;
    }

    StatementUpdate update_audits;
    update_audits.update(QualifiedTable("audit"))
        .set({Col("domain_code")})
        .to(BindParameter(1))
        .where(Col("domain_code") == BindParameter(2));

    if (!ExecutePrepared(handle, update_audits, [&](Handle& stmt) {
          stmt.bindText(domain.domain_code, 1);
          stmt.bindText(existing->domain_code, 2);
        })) {
      return false;
    }

    StatementDelete delete_visible_users;
    delete_visible_users.deleteFrom(QualifiedTable("visible_user"))
        .where(Col("domain_code") == BindParameter(1));

    if (!ExecutePrepared(handle, delete_visible_users,
                         [&](Handle& stmt) { stmt.bindText(existing->domain_code, 1); })) {
      return false;
    }
  }

  return ReplaceVisibleUsers(domain.domain_code, domain.visible_users, false);
}

bool Database::RemoveDomain(const std::string& identifier) {
  if (!is_open_) return false;

  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->domain_code.empty()) {
    return false;
  }

  ScopedHandle scoped_handle(*impl_->database);
  Handle& handle = scoped_handle.get();

  StatementDelete delete_visible_users;
  delete_visible_users.deleteFrom(QualifiedTable("visible_user"))
      .where(Col("domain_code") == BindParameter(1));

  StatementDelete delete_audits;
  delete_audits.deleteFrom(QualifiedTable("audit")).where(Col("domain_code") == BindParameter(1));

  StatementDelete delete_instances;
  delete_instances.deleteFrom(QualifiedTable("instance"))
      .where(Col("domain_code") == BindParameter(1));

  StatementDelete delete_domain;
  delete_domain.deleteFrom(QualifiedTable("domain")).where(Col("domain_code") == BindParameter(1));

  return ExecutePrepared(handle, delete_visible_users,
                         [&](Handle& stmt) { stmt.bindText(domain->domain_code, 1); }) &&
         ExecutePrepared(handle, delete_audits,
                         [&](Handle& stmt) { stmt.bindText(domain->domain_code, 1); }) &&
         ExecutePrepared(handle, delete_instances,
                         [&](Handle& stmt) { stmt.bindText(domain->domain_code, 1); }) &&
         ExecutePrepared(handle, delete_domain,
                         [&](Handle& stmt) { stmt.bindText(domain->domain_code, 1); });
}

std::vector<Domain> Database::GetDomains(const std::string& status_filter) {
  std::vector<Domain> domains;
  if (!is_open_) return domains;

  StatementSelect statement;
  statement.select(DomainResultColumns()).from("domain");
  if (!status_filter.empty()) {
    statement.where(Col("status") == BindParameter(1));
  }
  statement.order(Col("created_at").asDescOrder());

  ScopedHandle scoped_handle(*impl_->database);
  bool ok = QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        if (!status_filter.empty()) {
          handle.bindText(status_filter, 1);
        }
      },
      [&](Handle& handle) { domains.push_back(ReadDomain(handle)); });
  if (!ok) {
    domains.clear();
    return domains;
  }

  for (auto& domain : domains) {
    domain.visible_users = LoadVisibleUsers(*impl_->database, domain.domain_code);
  }
  return domains;
}

std::unique_ptr<Domain> Database::FindDomainByIdentifier(const std::string& identifier,
                                                         std::string* error) {
  if (!is_open_) return nullptr;
  if (error) {
    error->clear();
  }
  if (identifier.empty()) {
    return nullptr;
  }

  auto load_single = [&](const Expression& condition,
                         const std::string& value) -> std::unique_ptr<Domain> {
    StatementSelect statement;
    statement.select(DomainResultColumns()).from("domain").where(condition).limit(1);

    std::unique_ptr<Domain> domain;
    ScopedHandle scoped_handle(*impl_->database);
    QueryRows(
        scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(value, 1); },
        [&](Handle& handle) { domain = std::make_unique<Domain>(ReadDomain(handle)); });
    return domain;
  };

  auto domain = load_single(Col("domain_code") == BindParameter(1), identifier);
  if (domain) {
    return domain;
  }

  domain = load_single(Col("public_key") == BindParameter(1), identifier);
  if (domain) {
    return domain;
  }

  StatementSelect name_statement;
  name_statement.select(DomainResultColumns())
      .from("domain")
      .where(Col("name") == BindParameter(1))
      .order(Col("created_at").asDescOrder())
      .order(Col("domain_code").asDescOrder());

  int matches = 0;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), name_statement, [&](Handle& handle) { handle.bindText(identifier, 1); },
      [&](Handle& handle) {
        ++matches;
        if (matches == 1) {
          domain = std::make_unique<Domain>(ReadDomain(handle));
        } else {
          domain.reset();
        }
      });

  if (matches > 1 && error) {
    *error = "安全域名称存在多条匹配，请使用安全域编号或公钥";
  }
  return domain;
}

std::unique_ptr<Domain> Database::GetDomain(const std::string& identifier) {
  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->domain_code.empty()) {
    return nullptr;
  }

  domain->visible_users = LoadVisibleUsers(*impl_->database, domain->domain_code);
  domain->instances = GetDomainInstances(domain->domain_code);

  StatementSelect audit_statement;
  audit_statement.select(AuditResultColumns())
      .from("audit")
      .where(Col("domain_code") == BindParameter(1))
      .order(Col("apply_time").asDescOrder());

  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), audit_statement,
      [&](Handle& handle) { handle.bindText(domain->domain_code, 1); },
      [&](Handle& handle) { domain->audits.push_back(ReadAudit(handle)); });

  return domain;
}

bool Database::UpdateDomainStatus(const std::string& identifier, const std::string& status) {
  if (!is_open_) return false;

  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->domain_code.empty()) {
    return false;
  }

  StatementUpdate statement;
  statement.update(QualifiedTable("domain"))
      .set({Col("status")})
      .to(BindParameter(1))
      .set({Col("updated_at")})
      .to(BindParameter(2))
      .where(Col("domain_code") == BindParameter(3));

  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), statement, [&](Handle& handle) {
    handle.bindText(status, 1);
    handle.bindText(utils::GetCurrentTimestamp(), 2);
    handle.bindText(domain->domain_code, 3);
  });
}

bool Database::UpdateDomainStatusAndDescription(const std::string& identifier,
                                                const std::string& status,
                                                const std::string& description) {
  if (!is_open_) return false;

  auto domain = FindDomainByIdentifier(identifier);
  if (!domain || domain->domain_code.empty()) {
    return false;
  }

  StatementUpdate statement;
  statement.update(QualifiedTable("domain"))
      .set({Col("status")})
      .to(BindParameter(1))
      .set({Col("description")})
      .to(BindParameter(2))
      .set({Col("updated_at")})
      .to(BindParameter(3))
      .where(Col("domain_code") == BindParameter(4));

  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), statement, [&](Handle& handle) {
    handle.bindText(status, 1);
    handle.bindText(description, 2);
    handle.bindText(utils::GetCurrentTimestamp(), 3);
    handle.bindText(domain->domain_code, 4);
  });
}

bool Database::SaveDomainInstance(DomainInstance& detail) {
  if (!is_open_) return false;
  if (detail.instance_code.empty() || detail.domain_code.empty() || detail.status.empty() ||
      detail.name.empty() || detail.creator.empty()) {
    return false;
  }

  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), MakeDomainInstanceUpsertStatement(),
                         [&](Handle& handle) {
                           handle.bindText(detail.instance_code, 1);
                           handle.bindText(detail.domain_code, 2);
                           handle.bindText(detail.status, 3);
                           handle.bindText(detail.name, 4);
                           handle.bindText(detail.creator, 5);
                           handle.bindText(detail.disk_partition, 6);
                           handle.bindText(detail.created_at, 7);
                           handle.bindText(detail.volume_id, 8);
                           handle.bindInteger(detail.volume_size, 9);
                           handle.bindText(detail.auth_file, 10);
                           handle.bindText(detail.acl, 11);
                           handle.bindText(detail.extra, 12);
                         });
}

bool Database::UpdateDomainInstanceAuthFileAndAclByCode(const std::string& instance_code,
                                                        const std::string& auth_file,
                                                        const std::string& acl) {
  if (!is_open_ || instance_code.empty()) return false;

  StatementUpdate statement;
  statement.update(QualifiedTable("instance"))
      .set({Col("auth_file")})
      .to(BindParameter(1))
      .set({Col("acl")})
      .to(BindParameter(2))
      .where(Col("instance_code") == BindParameter(3));

  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), statement, [&](Handle& handle) {
    handle.bindText(auth_file, 1);
    handle.bindText(acl, 2);
    handle.bindText(instance_code, 3);
  });
}

std::unique_ptr<DomainInstance> Database::GetDomainInstance(const std::string& identifier,
                                                            std::string* error) {
  if (!is_open_) return nullptr;
  if (error) {
    error->clear();
  }
  if (identifier.empty()) {
    return nullptr;
  }

  StatementSelect exact_statement;
  exact_statement.select(DomainInstanceResultColumns())
      .from("instance")
      .where(Col("instance_code") == BindParameter(1))
      .limit(1);

  std::unique_ptr<DomainInstance> detail;
  {
    ScopedHandle scoped_handle(*impl_->database);
    QueryRows(
        scoped_handle.get(), exact_statement,
        [&](Handle& handle) { handle.bindText(identifier, 1); },
        [&](Handle& handle) {
          detail = std::make_unique<DomainInstance>(ReadDomainInstance(handle));
        });
  }

  if (!detail) {
    StatementSelect name_statement;
    name_statement.select(DomainInstanceResultColumns())
        .from("instance")
        .where(Col("name") == BindParameter(1))
        .order(Col("created_at").asDescOrder())
        .order(Col("instance_code").asDescOrder());

    int matches = 0;
    ScopedHandle scoped_handle(*impl_->database);
    QueryRows(
        scoped_handle.get(), name_statement,
        [&](Handle& handle) { handle.bindText(identifier, 1); },
        [&](Handle& handle) {
          ++matches;
          if (matches == 1) {
            detail = std::make_unique<DomainInstance>(ReadDomainInstance(handle));
          } else {
            detail.reset();
          }
        });
    if (matches > 1 && error) {
      *error = "实例名称存在多条匹配，请使用实例编号";
    }
  }

  if (detail) {
    detail->audits = GetAudits(detail->instance_code, -1);
  }
  return detail;
}

std::vector<DomainInstance> Database::GetDomainInstances(const std::string& domain_code,
                                                         const std::string& status_filter) {
  std::vector<DomainInstance> instances;
  if (!is_open_) return instances;

  StatementSelect statement;
  statement.select(DomainInstanceResultColumns()).from("instance");

  if (!domain_code.empty() && !status_filter.empty()) {
    statement.where((Col("domain_code") == BindParameter(1)) &&
                    (Col("status") == BindParameter(2)));
  } else if (!domain_code.empty()) {
    statement.where(Col("domain_code") == BindParameter(1));
  } else if (!status_filter.empty()) {
    statement.where(Col("status") == BindParameter(1));
  }

  statement.order(Col("created_at").asDescOrder());

  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        if (!domain_code.empty() && !status_filter.empty()) {
          handle.bindText(domain_code, 1);
          handle.bindText(status_filter, 2);
        } else if (!domain_code.empty()) {
          handle.bindText(domain_code, 1);
        } else if (!status_filter.empty()) {
          handle.bindText(status_filter, 1);
        }
      },
      [&](Handle& handle) { instances.push_back(ReadDomainInstance(handle)); });
  return instances;
}

bool Database::IsVolumeIdUsed(const std::string& volume_id, bool* query_ok) {
  if (query_ok) *query_ok = false;
  if (!is_open_ || volume_id.empty()) return false;

  StatementSelect statement;
  statement.select({LiteralValue(1)})
      .from("instance")
      .where(Col("volumn_id") == BindParameter(1))
      .limit(1);

  bool used = false;
  ScopedHandle scoped_handle(*impl_->database);
  bool ok = QueryRows(
      scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(volume_id, 1); },
      [&](Handle&) { used = true; });
  if (query_ok) {
    *query_ok = ok;
  }
  return used;
}

std::string Database::GetInstanceCodeByVolumeId(const std::string& volume_id) {
  if (!is_open_ || volume_id.empty()) return "";

  StatementSelect statement;
  statement.select({Col("instance_code")})
      .from("instance")
      .where(Col("volumn_id") == BindParameter(1))
      .order(Col("created_at").asDescOrder())
      .limit(1);

  std::string instance_code;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(volume_id, 1); },
      [&](Handle& handle) { instance_code = ColumnText(handle, 0); });
  return instance_code;
}

std::string Database::GetDiskPartitionByVolumeId(const std::string& volume_id) {
  if (!is_open_ || volume_id.empty()) return "";

  StatementSelect statement;
  statement.select({Col("disk_partition")})
      .from("instance")
      .where(Col("volumn_id") == BindParameter(1))
      .order(Col("created_at").asDescOrder())
      .limit(1);

  std::string disk_partition;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(volume_id, 1); },
      [&](Handle& handle) { disk_partition = ColumnText(handle, 0); });
  return disk_partition;
}

bool Database::UpdateInstanceStatusByCode(const std::string& instance_code,
                                          const std::string& status) {
  if (!is_open_ || instance_code.empty()) return false;

  StatementUpdate statement;
  statement.update(QualifiedTable("instance"))
      .set({Col("status")})
      .to(BindParameter(1))
      .where(Col("instance_code") == BindParameter(2));

  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), statement, [&](Handle& handle) {
    handle.bindText(status, 1);
    handle.bindText(instance_code, 2);
  });
}

bool Database::DeleteInstanceByCode(const std::string& instance_code) {
  if (!is_open_ || instance_code.empty()) return false;

  ScopedHandle scoped_handle(*impl_->database);
  Handle& handle = scoped_handle.get();

  StatementDelete delete_instance;
  delete_instance.deleteFrom(QualifiedTable("instance"))
      .where(Col("instance_code") == BindParameter(1));

  StatementDelete delete_audit;
  delete_audit.deleteFrom(QualifiedTable("audit")).where(Col("instance_code") == BindParameter(1));

  return ExecutePrepared(handle, delete_instance,
                         [&](Handle& stmt) { stmt.bindText(instance_code, 1); }) &&
         ExecutePrepared(handle, delete_audit,
                         [&](Handle& stmt) { stmt.bindText(instance_code, 1); });
}

bool Database::CreateAudit(Audit& audit) {
  if (!is_open_) return false;

  std::string domain_code_val = audit.domain_code;
  std::string applicant_val = audit.applicant;
  if (audit.apply_code.empty() || audit.instance_code.empty() || audit.status.empty() ||
      audit.apply_time.empty()) {
    return false;
  }

  if (domain_code_val.empty() || applicant_val.empty()) {
    auto instance = GetDomainInstance(audit.instance_code);
    if (!instance || instance->domain_code.empty()) {
      return false;
    }
    if (domain_code_val.empty()) {
      domain_code_val = instance->domain_code;
    }
    if (applicant_val.empty()) {
      applicant_val = instance->creator;
    }
  }

  std::string file_paths_json = json_helper::FileItemsToJsonArray(audit.file_items);
  std::string reason_value = NormalizeNullableText(audit.reason);

  ScopedHandle scoped_handle(*impl_->database);
  bool ok = ExecutePrepared(scoped_handle.get(), MakeAuditUpsertStatement(), [&](Handle& handle) {
    handle.bindText(audit.apply_code, 1);
    handle.bindInteger(audit.apply_type, 2);
    handle.bindText(audit.instance_code, 3);
    handle.bindText(domain_code_val, 4);
    handle.bindText(applicant_val, 5);
    handle.bindInteger(audit.file_count, 6);
    handle.bindInteger(audit.total_file_size, 7);
    handle.bindText(audit.status, 8);
    handle.bindText(audit.apply_time, 9);
    handle.bindText(reason_value, 10);
    handle.bindText(file_paths_json, 11);
  });
  if (!ok) {
    return false;
  }
  audit.domain_code = domain_code_val;
  audit.applicant = applicant_val;
  return true;
}

std::unique_ptr<Audit> Database::GetAuditByApplyCode(const std::string& apply_code) {
  if (!is_open_ || apply_code.empty()) return nullptr;

  StatementSelect statement;
  statement.select(AuditResultColumns())
      .from("audit")
      .where(Col("apply_code") == BindParameter(1))
      .limit(1);

  std::unique_ptr<Audit> request;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(apply_code, 1); },
      [&](Handle& handle) { request = std::make_unique<Audit>(ReadAudit(handle)); });
  return request;
}

std::vector<Audit> Database::GetAudits(const std::string& instance_code, int apply_type) {
  std::vector<Audit> requests;
  if (!is_open_) return requests;

  StatementSelect statement;
  statement.select(AuditResultColumns()).from("audit");

  if (!instance_code.empty() && apply_type >= 0) {
    statement.where((Col("instance_code") == BindParameter(1)) &&
                    (Col("apply_type") == BindParameter(2)));
  } else if (!instance_code.empty()) {
    statement.where(Col("instance_code") == BindParameter(1));
  } else if (apply_type >= 0) {
    statement.where(Col("apply_type") == BindParameter(1));
  }

  statement.order(Col("apply_time").asDescOrder());

  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        if (!instance_code.empty() && apply_type >= 0) {
          handle.bindText(instance_code, 1);
          handle.bindInteger(apply_type, 2);
        } else if (!instance_code.empty()) {
          handle.bindText(instance_code, 1);
        } else if (apply_type >= 0) {
          handle.bindInteger(apply_type, 1);
        }
      },
      [&](Handle& handle) { requests.push_back(ReadAudit(handle)); });
  return requests;
}

bool Database::UpdateAuditStatusByApplyCode(const std::string& apply_code,
                                            const std::string& status) {
  if (!is_open_ || apply_code.empty()) return false;

  StatementUpdate statement;
  statement.update(QualifiedTable("audit"))
      .set({Col("status")})
      .to(BindParameter(1))
      .where(Col("apply_code") == BindParameter(2));

  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), statement, [&](Handle& handle) {
    handle.bindText(status, 1);
    handle.bindText(apply_code, 2);
  });
}

bool Database::UpdateAuditFileItemsByApplyCode(const std::string& apply_code,
                                               const std::vector<FileItem>& items) {
  if (!is_open_ || apply_code.empty()) return false;

  StatementUpdate statement;
  statement.update(QualifiedTable("audit"))
      .set({Col("file_paths")})
      .to(BindParameter(1))
      .where(Col("apply_code") == BindParameter(2));

  std::string file_paths_json = json_helper::FileItemsToJsonArray(items);
  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), statement, [&](Handle& handle) {
    handle.bindText(file_paths_json, 1);
    handle.bindText(apply_code, 2);
  });
}

std::vector<Audit> Database::GetPendingAudits(const std::string& domain_code) {
  std::vector<Audit> requests;
  if (!is_open_) return requests;

  StatementSelect statement;
  statement.select(AuditResultColumns())
      .from("audit")
      .where(Col("status") == BindParameter(1))
      .order(Col("apply_time").asDescOrder());
  if (!domain_code.empty()) {
    statement.where((Col("status") == BindParameter(1)) &&
                    (Col("domain_code") == BindParameter(2)));
  }

  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        handle.bindText("待审核", 1);
        if (!domain_code.empty()) {
          handle.bindText(domain_code, 2);
        }
      },
      [&](Handle& handle) { requests.push_back(ReadAudit(handle)); });
  return requests;
}

bool Database::AddMessage(const Message& message) {
  if (!is_open_) return false;
  if (message.recipient.empty() || message.message_code.empty() || message.content.empty() ||
      message.created_at.empty()) {
    return false;
  }

  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), MakeMessageUpsertStatement(), [&](Handle& handle) {
    handle.bindText(message.recipient, 1);
    handle.bindText(message.message_code, 2);
    handle.bindText(message.content, 3);
    handle.bindInteger(message.read ? 1 : 0, 4);
    handle.bindText(message.created_at, 5);
    handle.bindText(message.extra_info, 6);
  });
}

std::vector<Message> Database::GetMessages(const std::string& recipient,
                                           const std::string& filter) {
  std::vector<Message> messages;
  if (!is_open_) return messages;

  StatementSelect statement;
  statement.select(MessageResultColumns())
      .from("message")
      .where(Col("recipient") == BindParameter(1))
      .order(Col("created_at").asDescOrder());
  if (filter == "unread") {
    statement.where((Col("recipient") == BindParameter(1)) && (Col("read") == BindParameter(2)));
  }

  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        handle.bindText(recipient, 1);
        if (filter == "unread") {
          handle.bindInteger(0, 2);
        }
      },
      [&](Handle& handle) { messages.push_back(ReadMessage(handle)); });
  return messages;
}

std::unique_ptr<Message> Database::GetMessageByCode(const std::string& message_code) {
  if (!is_open_ || message_code.empty()) return nullptr;

  StatementSelect statement;
  statement.select(MessageResultColumns())
      .from("message")
      .where(Col("message_code") == BindParameter(1))
      .limit(1);

  std::unique_ptr<Message> msg;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement, [&](Handle& handle) { handle.bindText(message_code, 1); },
      [&](Handle& handle) { msg = std::make_unique<Message>(ReadMessage(handle)); });
  return msg;
}

std::unique_ptr<Message> Database::GetMessageByCode(const std::string& recipient,
                                                    const std::string& message_code) {
  auto msg = GetMessageByCode(message_code);
  if (!msg) {
    return nullptr;
  }
  if (!recipient.empty() && msg->recipient != recipient) {
    return nullptr;
  }
  return msg;
}

bool Database::MarkMessageAsReadByCode(const std::string& message_code) {
  if (!is_open_ || message_code.empty()) return false;

  StatementUpdate statement;
  statement.update(QualifiedTable("message"))
      .set({Col("read")})
      .to(BindParameter(1))
      .where(Col("message_code") == BindParameter(2));

  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), statement, [&](Handle& handle) {
    handle.bindInteger(1, 1);
    handle.bindText(message_code, 2);
  });
}

int Database::MarkAllMessagesAsRead(const std::string& recipient) {
  if (!is_open_) return 0;

  int count = 0;
  StatementSelect count_statement;
  count_statement.select({Expression::function("COUNT").invokeAll()})
      .from("message")
      .where((Col("read") == BindParameter(1)) && (Col("recipient") == BindParameter(2)));

  {
    ScopedHandle scoped_handle(*impl_->database);
    QueryRows(
        scoped_handle.get(), count_statement,
        [&](Handle& handle) {
          handle.bindInteger(0, 1);
          handle.bindText(recipient, 2);
        },
        [&](Handle& handle) { count = static_cast<int>(handle.getInteger(0)); });
  }

  StatementUpdate update_statement;
  update_statement.update(QualifiedTable("message"))
      .set({Col("read")})
      .to(BindParameter(1))
      .where(Col("recipient") == BindParameter(2));

  ScopedHandle scoped_handle(*impl_->database);
  ExecutePrepared(scoped_handle.get(), update_statement, [&](Handle& handle) {
    handle.bindInteger(1, 1);
    handle.bindText(recipient, 2);
  });
  return count;
}

bool Database::DeleteMessageByCode(const std::string& message_code) {
  if (!is_open_ || message_code.empty()) return false;

  StatementDelete statement;
  statement.deleteFrom(QualifiedTable("message")).where(Col("message_code") == BindParameter(1));

  ScopedHandle scoped_handle(*impl_->database);
  return ExecutePrepared(scoped_handle.get(), statement,
                         [&](Handle& handle) { handle.bindText(message_code, 1); });
}

int Database::GetUnreadCount(const std::string& recipient) {
  if (!is_open_) return 0;

  StatementSelect statement;
  statement.select({Expression::function("COUNT").invokeAll()})
      .from("message")
      .where((Col("read") == BindParameter(1)) && (Col("recipient") == BindParameter(2)));

  int count = 0;
  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        handle.bindInteger(0, 1);
        handle.bindText(recipient, 2);
      },
      [&](Handle& handle) { count = static_cast<int>(handle.getInteger(0)); });
  return count;
}

std::vector<DomainInstance> Database::GetPendingInstances(const std::string& creator_username) {
  std::vector<DomainInstance> instances;
  if (!is_open_) return instances;

  Join join;
  join.table(TableOrSubquery("instance").as("i"))
      .join(TableOrSubquery("domain").as("d"))
      .on(Col("i", "domain_code") == Col("d", "domain_code"));

  StatementSelect statement;
  statement
      .select({Col("i", "instance_code"), Col("i", "domain_code"), Col("i", "status"),
               Col("i", "name"), Col("i", "creator"), Col("i", "disk_partition"),
               Col("i", "created_at"), Col("i", "volumn_id"), Col("i", "volumn_size"),
               Col("i", "auth_file"), Col("i", "acl"), Col("i", "extra")})
      .from(join)
      .where((Col("i", "status") == BindParameter(1)) && (Col("d", "creator") == BindParameter(2)));

  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        handle.bindText("待审核", 1);
        handle.bindText(creator_username, 2);
      },
      [&](Handle& handle) { instances.push_back(ReadDomainInstance(handle)); });
  return instances;
}

std::vector<Audit> Database::GetPendingApplyAuditsForCreator(const std::string& creator_username,
                                                             int apply_type) {
  std::vector<Audit> requests;
  if (!is_open_) return requests;

  Join join;
  join.table(TableOrSubquery("audit").as("e"))
      .join(TableOrSubquery("domain").as("d"))
      .on(Col("e", "domain_code") == Col("d", "domain_code"));

  StatementSelect statement;
  statement
      .select({Col("e", "apply_code"), Col("e", "apply_type"), Col("e", "instance_code"),
               Col("e", "domain_code"), Col("e", "applicant"), Col("e", "file_count"),
               Col("e", "total_file_size"), Col("e", "status"), Col("e", "apply_time"),
               Col("e", "reason"), Col("e", "file_paths")})
      .from(join)
      .where((Col("e", "status") == BindParameter(1)) && (Col("d", "creator") == BindParameter(2)))
      .order(Col("e", "apply_time").asDescOrder());

  if (apply_type >= 0) {
    statement.where((Col("e", "status") == BindParameter(1)) &&
                    (Col("d", "creator") == BindParameter(2)) &&
                    (Col("e", "apply_type") == BindParameter(3)));
  }

  ScopedHandle scoped_handle(*impl_->database);
  QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        handle.bindText("待审核", 1);
        handle.bindText(creator_username, 2);
        if (apply_type >= 0) {
          handle.bindInteger(apply_type, 3);
        }
      },
      [&](Handle& handle) { requests.push_back(ReadAudit(handle)); });
  return requests;
}

bool Database::GetTableData(const std::string& table, std::vector<std::string>& columns,
                            std::vector<std::vector<std::string>>& rows) {
  if (!is_open_ || !IsSafeIdentifier(table)) return false;

  columns.clear();
  rows.clear();

  StatementPragma pragma_statement;
  pragma_statement.pragma(Pragma::tableInfo()).with(table);

  {
    ScopedHandle scoped_handle(*impl_->database);
    if (!QueryRows(scoped_handle.get(), pragma_statement,
                   [&](Handle& handle) { columns.push_back(ColumnText(handle, 1)); })) {
      return false;
    }
  }

  if (columns.empty()) {
    return false;
  }

  StatementSelect select_statement;
  select_statement.select({Column::all()}).from(table);

  ScopedHandle scoped_handle(*impl_->database);
  Handle& handle = scoped_handle.get();
  if (!handle.prepare(select_statement)) {
    return false;
  }

  int column_count = handle.getNumberOfColumns();
  bool ok = true;
  while ((ok = handle.step()) && !handle.done()) {
    std::vector<std::string> row;
    row.reserve(static_cast<size_t>(column_count));
    for (int i = 0; i < column_count; ++i) {
      row.push_back(ColumnValueAsString(handle, i));
    }
    rows.push_back(std::move(row));
  }
  if (handle.isPrepared()) {
    handle.finalize();
  }
  return ok;
}

bool Database::ListTables(std::vector<std::string>& tables) {
  if (!is_open_) return false;
  tables.clear();

  StatementSelect statement;
  statement.select({Col("name")})
      .from(TableOrSubquery::master())
      .where((Col("type") == BindParameter(1)) && Col("name").notLike(BindParameter(2)))
      .order(Col("name").asAscOrder());

  ScopedHandle scoped_handle(*impl_->database);
  return QueryRows(
      scoped_handle.get(), statement,
      [&](Handle& handle) {
        handle.bindText("table", 1);
        handle.bindText("sqlite_%", 2);
      },
      [&](Handle& handle) { tables.push_back(ColumnText(handle, 0)); });
}
