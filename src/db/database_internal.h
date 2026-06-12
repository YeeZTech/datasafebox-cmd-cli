#ifndef DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_INTERNAL_H_
#define DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_INTERNAL_H_

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <utility>

#include <WCDB/WCDBCpp.h>

#include "db/database.h"
#include "db/database_path.h"
#include "db/database_path_internal.h"
#include "utils/json_helper.h"
#include "utils/utils.h"

// Internal to src/db: WCDB row mappers, prepared statements, and the connection Impl shared by
// the per-domain Database method files.
class Database::Impl {
 public:
  std::unique_ptr<WCDB::Database> database;
  std::string current_db_path;
};

namespace db_internal {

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

inline bool IsNullLiteral(const std::string& value) { return value == "null"; }

inline std::string NormalizeNullableText(const std::string& value) {
  return IsNullLiteral(value) ? "" : value;
}

inline std::string ToStdString(const UnsafeStringView& value) { return std::string(value); }

inline Column Col(const char* name) { return Column(name); }

inline Column Col(const char* table, const char* name) {
  Column column(name);
  column.table(table);
  return column;
}

inline std::string ColumnText(StatementOperation& stmt, int index) {
  return stmt.getType(index) == ColumnType::Null ? "" : ToStdString(stmt.getText(index));
}

inline User ReadUser(StatementOperation& stmt) {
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

inline VisibleUser ReadVisibleUser(StatementOperation& stmt) {
  VisibleUser user;
  user.domain_code = ColumnText(stmt, 0);
  user.auth_user_id = ColumnText(stmt, 1);
  return user;
}

inline Domain ReadDomain(StatementOperation& stmt) {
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

inline void PopulateWhitelist(DomainInstance& instance) {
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

inline DomainInstance ReadDomainInstance(StatementOperation& stmt) {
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

inline Audit ReadAudit(StatementOperation& stmt) {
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

inline Message ReadMessage(StatementOperation& stmt) {
  Message msg;
  msg.recipient = ColumnText(stmt, 0);
  msg.message_code = ColumnText(stmt, 1);
  msg.content = ColumnText(stmt, 2);
  msg.read = stmt.getInteger(3) == 1;
  msg.created_at = ColumnText(stmt, 4);
  msg.extra_info = ColumnText(stmt, 5);
  return msg;
}

inline ResultColumns UserResultColumns() {
  return ResultColumns{Col("username"),       Col("password"),        Col("created_at"),
                       Col("token"),          Col("refresh_token"),   Col("auth_user_id"),
                       Col("auth_user_name"), Col("phone"),           Col("email"),
                       Col("avatar"),         Col("last_login_time"), Col("is_set_password")};
}

inline ResultColumns VisibleUserResultColumns() {
  return ResultColumns{Col("domain_code"), Col("auth_user_id")};
}

inline ResultColumns DomainResultColumns() {
  return ResultColumns{Col("domain_code"), Col("name"),        Col("creator"),
                       Col("status"),      Col("payer"),       Col("description"),
                       Col("public_key"),  Col("private_key"), Col("created_at"),
                       Col("updated_at")};
}

inline ResultColumns DomainInstanceResultColumns() {
  return ResultColumns{Col("instance_code"), Col("domain_code"), Col("status"),
                       Col("name"),          Col("creator"),     Col("disk_partition"),
                       Col("created_at"),    Col("volumn_id"),   Col("volumn_size"),
                       Col("auth_file"),     Col("acl"),         Col("extra")};
}

inline ResultColumns AuditResultColumns() {
  return ResultColumns{Col("apply_code"),      Col("apply_type"), Col("instance_code"),
                       Col("domain_code"),     Col("applicant"),  Col("file_count"),
                       Col("total_file_size"), Col("status"),     Col("apply_time"),
                       Col("reason"),          Col("file_paths")};
}

inline ResultColumns MessageResultColumns() {
  return ResultColumns{Col("recipient"), Col("message_code"), Col("content"),
                       Col("read"),      Col("created_at"),   Col("extra_info")};
}

inline Expression CoalescedUpdatedAt() {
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
inline bool ExecutePrepared(Handle& handle, const Statement& statement, Binder&& binder) {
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

template <typename Binder, typename RowHandler>
inline bool QueryRows(Handle& handle, const Statement& statement, Binder&& binder,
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
inline bool QueryRows(Handle& handle, const Statement& statement, RowHandler&& row_handler) {
  return QueryRows(
      handle, statement, [](Handle&) {}, std::forward<RowHandler>(row_handler));
}

inline StatementInsert MakeVisibleUserInsertStatement() {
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

inline StatementInsert MakeDomainUpsertStatement() {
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

inline StatementInsert MakeUserUpsertStatement() {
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

inline StatementInsert MakeDomainInstanceUpsertStatement() {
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

inline StatementInsert MakeAuditUpsertStatement() {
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

inline StatementInsert MakeMessageUpsertStatement() {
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

inline StatementCreateTable MakeCreateDomainTableStatement() {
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

inline StatementCreateTable MakeCreateVisibleUserTableStatement() {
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

inline StatementCreateTable MakeCreateInstanceTableStatement() {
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

inline StatementCreateTable MakeCreateUserTableStatement() {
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

inline StatementCreateTable MakeCreateAuditTableStatement() {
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

inline StatementCreateTable MakeCreateMessageTableStatement() {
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

inline std::vector<VisibleUser> LoadVisibleUsers(WCDB::Database& database,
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

inline bool IsSafeIdentifier(const std::string& name) {
  if (name.empty()) return false;
  auto is_alpha = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  auto is_digit = [](char c) { return (c >= '0' && c <= '9'); };
  if (!(is_alpha(name.front()) || name.front() == '_')) return false;
  for (char c : name) {
    if (!(is_alpha(c) || is_digit(c) || c == '_')) return false;
  }
  return true;
}

inline std::string ColumnValueAsString(StatementOperation& stmt, int index) {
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

}  // namespace db_internal

#endif  // DATASAFEBOX_CMD_CLI_SRC_DB_DATABASE_INTERNAL_H_
