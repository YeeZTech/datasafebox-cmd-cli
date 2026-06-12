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
