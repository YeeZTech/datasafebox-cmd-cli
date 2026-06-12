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
