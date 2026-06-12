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
