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
#include "database_path_internal.h"
#include "db/database_internal.h"
#include "utils/json_helper.h"
#include "utils/utils.h"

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

using db_internal::AuditResultColumns;
using db_internal::CoalescedUpdatedAt;
using db_internal::Col;
using db_internal::ColumnText;
using db_internal::ColumnValueAsString;
using db_internal::DomainInstanceResultColumns;
using db_internal::DomainResultColumns;
using db_internal::ExecutePrepared;
using db_internal::IsNullLiteral;
using db_internal::IsSafeIdentifier;
using db_internal::LoadVisibleUsers;
using db_internal::MakeAuditUpsertStatement;
using db_internal::MakeCreateAuditTableStatement;
using db_internal::MakeCreateDomainTableStatement;
using db_internal::MakeCreateInstanceTableStatement;
using db_internal::MakeCreateMessageTableStatement;
using db_internal::MakeCreateUserTableStatement;
using db_internal::MakeCreateVisibleUserTableStatement;
using db_internal::MakeDomainInstanceUpsertStatement;
using db_internal::MakeDomainUpsertStatement;
using db_internal::MakeMessageUpsertStatement;
using db_internal::MakeUserUpsertStatement;
using db_internal::MakeVisibleUserInsertStatement;
using db_internal::MessageResultColumns;
using db_internal::NormalizeNullableText;
using db_internal::PopulateWhitelist;
using db_internal::QueryRows;
using db_internal::ReadAudit;
using db_internal::ReadDomain;
using db_internal::ReadDomainInstance;
using db_internal::ReadMessage;
using db_internal::ReadUser;
using db_internal::ReadVisibleUser;
using db_internal::ScopedHandle;
using db_internal::ToStdString;
using db_internal::UserResultColumns;
using db_internal::VisibleUserResultColumns;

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

bool Database::SaveSession(const std::string& username) {
  return database_path::internal::WriteSessionAuthUserId(username);
}

std::string Database::LoadSession() { return database_path::internal::ReadSessionAuthUserId(); }

bool Database::ClearSession() { return database_path::internal::ClearSessionAuthUserId(); }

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
