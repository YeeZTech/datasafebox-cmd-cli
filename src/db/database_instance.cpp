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
