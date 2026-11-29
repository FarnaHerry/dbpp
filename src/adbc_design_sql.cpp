module;

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

module dbpp.adbc;

import std;
import dbpp.types;
import dbpp.i18n;

namespace dbpp {

std::string TableDesignSqlPlan::PreviewSql() const {
  if (statements.empty()) {
    return {};
  }
  std::string out;
  for (std::size_t i = 0; i < statements.size(); ++i) {
    if (i > 0) {
      out += ";\n";
    }
    out += statements[i];
  }
  out.push_back(';');
  return out;
}

std::string BuildAlterColumnNullableSql(Dialect dialect, const DbObject& object,
                                        std::string_view column_name, bool nullable) {
  const std::string_view col = detail::AdbcTrimAscii(column_name);
  if (col.empty() || dialect == Dialect::Sqlite || dialect == Dialect::Mysql ||
      dialect == Dialect::Redis) {
    return {};
  }
  return "ALTER TABLE " + QualifiedName(dialect, object) + " ALTER COLUMN " +
         QuoteIdentifier(dialect, col) + (nullable ? " DROP NOT NULL" : " SET NOT NULL");
}

std::string BuildAlterColumnDefaultSql(Dialect dialect, const DbObject& object,
                                       std::string_view column_name,
                                       std::string_view default_expr) {
  const std::string_view col = detail::AdbcTrimAscii(column_name);
  if (col.empty() || dialect == Dialect::Sqlite || dialect == Dialect::Mysql ||
      dialect == Dialect::Redis) {
    return {};
  }
  const std::string_view def = detail::AdbcTrimAscii(default_expr);
  if (def.empty()) {
    return "ALTER TABLE " + QualifiedName(dialect, object) + " ALTER COLUMN " +
           QuoteIdentifier(dialect, col) + " DROP DEFAULT";
  }
  return "ALTER TABLE " + QualifiedName(dialect, object) + " ALTER COLUMN " +
         QuoteIdentifier(dialect, col) + " SET DEFAULT " + std::string(def);
}

std::string BuildModifyColumnMysqlSql(const DbObject& object, std::string_view column_name,
                                      std::string_view column_type, bool nullable,
                                      std::string_view default_expr) {
  const std::string_view col = detail::AdbcTrimAscii(column_name);
  const std::string_view type = detail::AdbcTrimAscii(column_type);
  const std::string_view def = detail::AdbcTrimAscii(default_expr);
  if (col.empty() || type.empty()) {
    return {};
  }
  std::string sql = "ALTER TABLE " + QualifiedName(Dialect::Mysql, object) + " MODIFY COLUMN " +
                    QuoteIdentifier(Dialect::Mysql, col) + " " + std::string(type) +
                    (nullable ? " NULL" : " NOT NULL");
  if (!def.empty()) {
    sql += " DEFAULT ";
    sql.append(def);
  }
  return sql;
}

namespace {

const PendingColumnEdit* FindEditByColumnIndex(const std::vector<PendingColumnEdit>& edits,
                                               std::size_t col_index) noexcept {
  for (const PendingColumnEdit& edit : edits) {
    if (edit.column_index == col_index) {
      return &edit;
    }
  }
  return nullptr;
}

void AppendStatementIfNotEmpty(std::vector<std::string>& out, std::string sql) {
  if (!sql.empty()) {
    out.push_back(std::move(sql));
  }
}

} // namespace

TableDesignSqlPlan BuildTableDesignSqlPlan(
    Dialect dialect, const DbObject& object, const std::optional<std::string>& pending_table_name,
    const std::vector<PendingColumnEdit>& column_edits,
    const std::vector<std::size_t>& column_drops,
    const std::vector<PendingAddColumn>& column_adds) {
  TableDesignSqlPlan plan;
  if (dialect == Dialect::Redis) {
    return plan;
  }

  std::vector<std::size_t> valid_drops;
  std::unordered_set<std::size_t> drop_set;
  valid_drops.reserve(column_drops.size());
  for (const std::size_t idx : column_drops) {
    if (idx < object.columns.size() && drop_set.insert(idx).second) {
      valid_drops.push_back(idx);
    }
  }

  std::optional<std::string> trimmed_table_name;
  if (pending_table_name.has_value()) {
    const std::string_view trimmed = detail::AdbcTrimAscii(*pending_table_name);
    if (trimmed.empty()) {
      plan.errors.push_back(std::string(Tr("Table name cannot be empty", "表名不能为空")));
    } else if (trimmed != object.name) {
      trimmed_table_name = std::string(trimmed);
    }
  }

  std::unordered_set<std::string> seen_names_lower;
  std::size_t surviving_existing = 0;

  for (std::size_t i = 0; i < object.columns.size(); ++i) {
    if (drop_set.contains(i)) {
      continue;
    }
    ++surviving_existing;
    const ColumnMeta& orig = object.columns[i];
    const PendingColumnEdit* edit = FindEditByColumnIndex(column_edits, i);
    std::string effective_name = orig.name;
    if (edit != nullptr) {
      if (edit->name.has_value()) {
        const std::string_view trimmed = detail::AdbcTrimAscii(*edit->name);
        if (trimmed.empty()) {
          plan.errors.push_back(TrFmt("Column '{0}': new name cannot be empty",
                                      "列 '{0}': 新列名不能为空", {orig.name}));
        } else {
          effective_name = std::string(trimmed);
        }
      }
      if (edit->type.has_value()) {
        const std::string_view trimmed = detail::AdbcTrimAscii(*edit->type);
        if (trimmed.empty()) {
          plan.errors.push_back(TrFmt("Column '{0}': type cannot be empty",
                                      "列 '{0}': 类型不能为空", {effective_name}));
        }
      }
    }
    const std::string lower_name = detail::AdbcLowerAscii(effective_name);
    if (!seen_names_lower.insert(lower_name).second) {
      plan.errors.push_back(
          TrFmt("Duplicate column name: {0}", "列名重复: {0}", {effective_name}));
    }
  }

  struct ValidAdd {
    std::string name;
    std::string type;
    bool nullable = true;
    std::string default_expr;
    bool emitted = false;
  };
  std::vector<ValidAdd> valid_adds;
  valid_adds.reserve(column_adds.size());

  for (std::size_t i = 0; i < column_adds.size(); ++i) {
    const PendingAddColumn& add = column_adds[i];
    const std::string_view name = detail::AdbcTrimAscii(add.name);
    const std::string_view type = detail::AdbcTrimAscii(add.type);
    const std::string_view def = detail::AdbcTrimAscii(add.default_expr);
    const std::string idx_str = std::to_string(i + 1);
    if (name.empty() && type.empty()) {
      plan.errors.push_back(TrFmt("New column #{0}: name and type are required",
                                  "新增字段 #{0}: 请填写列名和类型", {idx_str}));
      continue;
    }
    if (name.empty()) {
      plan.errors.push_back(TrFmt("New column #{0}: column name is required",
                                  "新增字段 #{0}: 列名不能为空", {idx_str}));
      continue;
    }
    if (type.empty()) {
      plan.errors.push_back(TrFmt("New column #{0} ({1}): column type is required",
                                  "新增字段 #{0} ({1}): 请填写列类型",
                                  {idx_str, std::string(name)}));
      continue;
    }
    const std::string lower_name = detail::AdbcLowerAscii(name);
    if (!seen_names_lower.insert(lower_name).second) {
      plan.errors.push_back(
          TrFmt("Duplicate column name: {0}", "列名重复: {0}", {std::string(name)}));
    }
    valid_adds.push_back(ValidAdd{
        .name = std::string(name),
        .type = std::string(type),
        .nullable = add.nullable,
        .default_expr = std::string(def),
        .emitted = false,
    });
  }

  if (!object.columns.empty() && surviving_existing == 0 && valid_adds.empty() &&
      column_adds.empty()) {
    plan.errors.push_back(
        std::string(Tr("Cannot drop all columns from a table", "不能删除表中的所有列")));
  }

  // 1. If all existing columns are being dropped and we have a replacement column whose name
  //    does not conflict with any dropped column, add it first so the table never has 0 columns.
  if (surviving_existing == 0 && !valid_drops.empty() && !valid_adds.empty()) {
    std::unordered_set<std::string> dropped_names_lower;
    for (const std::size_t drop_idx : valid_drops) {
      dropped_names_lower.insert(detail::AdbcLowerAscii(object.columns[drop_idx].name));
    }
    for (ValidAdd& add : valid_adds) {
      if (!dropped_names_lower.contains(detail::AdbcLowerAscii(add.name))) {
        AppendStatementIfNotEmpty(
            plan.statements,
            BuildAddColumnSql(dialect, object, add.name, add.type, add.nullable, add.default_expr));
        add.emitted = true;
        break;
      }
    }
  }

  // 2. Column renames and alterations on surviving existing columns.
  for (std::size_t i = 0; i < object.columns.size(); ++i) {
    if (drop_set.contains(i)) {
      continue;
    }
    const PendingColumnEdit* edit = FindEditByColumnIndex(column_edits, i);
    if (edit == nullptr) {
      continue;
    }
    const ColumnMeta& orig = object.columns[i];
    std::string active_name = orig.name;
    if (edit->name.has_value()) {
      const std::string_view new_name = detail::AdbcTrimAscii(*edit->name);
      if (!new_name.empty() && new_name != orig.name) {
        AppendStatementIfNotEmpty(plan.statements,
                                  BuildRenameColumnSql(dialect, object, orig.name, new_name));
        active_name = std::string(new_name);
      }
    }
    if (dialect == Dialect::Sqlite) {
      continue;
    }

    const std::string orig_type_trimmed(detail::AdbcTrimAscii(orig.type));
    const std::string orig_def_trimmed(detail::AdbcTrimAscii(orig.default_expr));
    const std::string eff_type =
        edit->type.has_value() ? std::string(detail::AdbcTrimAscii(*edit->type)) : orig_type_trimmed;
    const bool eff_nullable = edit->nullable.has_value() ? *edit->nullable : orig.nullable;
    const std::string eff_def = edit->default_expr.has_value()
                                    ? std::string(detail::AdbcTrimAscii(*edit->default_expr))
                                    : orig_def_trimmed;

    const bool type_changed =
        edit->type.has_value() && !eff_type.empty() && eff_type != orig_type_trimmed;
    const bool nullable_changed =
        edit->nullable.has_value() && eff_nullable != orig.nullable;
    const bool default_changed =
        edit->default_expr.has_value() && eff_def != orig_def_trimmed;

    if (!type_changed && !nullable_changed && !default_changed) {
      continue;
    }
    if (dialect == Dialect::Mysql) {
      const std::string mysql_type = eff_type.empty() ? std::string{"TEXT"} : eff_type;
      AppendStatementIfNotEmpty(
          plan.statements,
          BuildModifyColumnMysqlSql(object, active_name, mysql_type, eff_nullable, eff_def));
    } else {
      if (type_changed) {
        AppendStatementIfNotEmpty(
            plan.statements,
            BuildAlterColumnTypeSql(dialect, object, active_name, eff_type, eff_nullable));
      }
      if (nullable_changed) {
        AppendStatementIfNotEmpty(
            plan.statements,
            BuildAlterColumnNullableSql(dialect, object, active_name, eff_nullable));
      }
      if (default_changed) {
        AppendStatementIfNotEmpty(
            plan.statements, BuildAlterColumnDefaultSql(dialect, object, active_name, eff_def));
      }
    }
  }

  // 3. Dropped columns.
  for (const std::size_t drop_idx : valid_drops) {
    AppendStatementIfNotEmpty(
        plan.statements, BuildDropColumnSql(dialect, object, object.columns[drop_idx].name));
  }

  // 4. Added columns.
  for (const ValidAdd& add : valid_adds) {
    if (add.emitted) {
      continue;
    }
    AppendStatementIfNotEmpty(
        plan.statements,
        BuildAddColumnSql(dialect, object, add.name, add.type, add.nullable, add.default_expr));
  }

  // 5. Table rename always executes last so prior statements reference the original table name.
  if (trimmed_table_name.has_value()) {
    AppendStatementIfNotEmpty(plan.statements,
                              BuildRenameTableSql(dialect, object, *trimmed_table_name));
    plan.renamed_table = *trimmed_table_name;
  }

  return plan;
}

} // namespace dbpp
