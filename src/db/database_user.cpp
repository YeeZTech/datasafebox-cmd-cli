#include "db/database_internal.h"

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
