module;

#include <huxerui/datatable.h>
#include <huxerui/huxerui.h>
#include <huxerui/task.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

module dbpp.db;

import std;
import dbpp.settings;
import dbpp.i18n;
import dbpp.types;
import dbpp.adbc;

namespace dbpp {

namespace {

bool SupportsTransactionalDdl(Dialect dialect) noexcept {
  return dialect == Dialect::Sqlite || dialect == Dialect::Postgresql ||
         dialect == Dialect::Duckdb;
}

class ScopedDdlTransaction {
 public:
  explicit ScopedDdlTransaction(AdbcSession& session) : session_(session) {
    if (SupportsTransactionalDdl(session_.dialect) && !session_.in_transaction) {
      std::string err;
      if (SetAutocommitBlocking(session_, false, err)) {
        managed_ = true;
        active_ = true;
      }
    }
  }

  ScopedDdlTransaction(const ScopedDdlTransaction&) = delete;
  ScopedDdlTransaction& operator=(const ScopedDdlTransaction&) = delete;

  ~ScopedDdlTransaction() { Rollback(false); }

  bool Rollback(bool connection_lost = false) {
    if (!active_) {
      return false;
    }
    active_ = false;
    if (connection_lost) {
      return false;
    }
    std::string rb_err;
    (void)RollbackTransactionBlocking(session_, rb_err);
    (void)SetAutocommitBlocking(session_, true, rb_err);
    return true;
  }

  bool Commit(std::string& error_out) {
    if (!active_) {
      return true;
    }
    active_ = false;
    if (!CommitTransactionBlocking(session_, error_out)) {
      std::string rb_err;
      (void)RollbackTransactionBlocking(session_, rb_err);
      (void)SetAutocommitBlocking(session_, true, rb_err);
      return false;
    }
    std::string ac_err;
    (void)SetAutocommitBlocking(session_, true, ac_err);
    return true;
  }

 private:
  AdbcSession& session_;
  bool managed_ = false;
  bool active_ = false;
};

std::optional<std::uint64_t> ParseDesignDraftRowId(std::string_view id) {
  if (!id.starts_with("draft:")) {
    return std::nullopt;
  }
  std::uint64_t draft_id = 0;
  const char* begin = id.data() + 6;
  const char* end_ptr = id.data() + id.size();
  const auto [end, error] = std::from_chars(begin, end_ptr, draft_id);
  if (error != std::errc{} || end != end_ptr) {
    return std::nullopt;
  }
  return draft_id;
}

PendingAddColumn* FindAddColumnMutable(std::vector<PendingAddColumn>& adds,
                                       std::uint64_t draft_id) noexcept {
  for (PendingAddColumn& add : adds) {
    if (add.draft_id == draft_id) {
      return &add;
    }
  }
  return nullptr;
}

void EraseEmptyColumnEdit(std::vector<PendingColumnEdit>& edits, std::size_t col_index) {
  std::erase_if(edits, [col_index](const PendingColumnEdit& edit) {
    return edit.column_index == col_index && edit.IsEmpty();
  });
}

PendingColumnEdit& GetOrCreateColumnEdit(std::vector<PendingColumnEdit>& edits,
                                         std::size_t col_index) {
  for (PendingColumnEdit& edit : edits) {
    if (edit.column_index == col_index) {
      return edit;
    }
  }
  PendingColumnEdit edit;
  edit.column_index = col_index;
  edits.push_back(std::move(edit));
  return edits.back();
}

} // namespace

SchemaCommitResult CommitTableDesignBlocking(AdbcSession& session,
                                             const std::vector<std::string>& statements) {
  if (session.IsClosed()) {
    return SchemaCommitResult{
        .statements_executed = 0,
        .rolled_back = true,
        .connection_lost = true,
        .error = std::string(Tr("Connection is closed", "连接已关闭")),
        .sqlstate = {},
    };
  }
  if (session.read_only) {
    return SchemaCommitResult{
        .statements_executed = 0,
        .rolled_back = true,
        .connection_lost = false,
        .error = ReadOnlyWriteBlockedMessage(),
        .sqlstate = {},
    };
  }
  if (statements.empty()) {
    return {};
  }

  ScopedDdlTransaction tx(session);
  std::size_t executed = 0;
  for (const std::string& sql : statements) {
    if (detail::DbTrimAscii(sql).empty()) {
      continue;
    }
    const AdbcQueryResult res = ExecuteBlocking(session, sql, false, 0);
    if (!res.error.empty()) {
      const bool rolled = tx.Rollback(res.connection_lost);
      return SchemaCommitResult{
          .statements_executed = rolled ? 0 : executed,
          .rolled_back = rolled,
          .connection_lost = res.connection_lost,
          .error = res.error,
          .sqlstate = res.sqlstate,
      };
    }
    ++executed;
  }

  std::string commit_err;
  if (!tx.Commit(commit_err)) {
    return SchemaCommitResult{
        .statements_executed = 0,
        .rolled_back = true,
        .connection_lost = IsConnectionLostError(0, commit_err),
        .error = TrFmt("Failed to commit transaction: {0}", "提交事务失败: {0}", {commit_err}),
        .sqlstate = {},
    };
  }

  return SchemaCommitResult{
      .statements_executed = executed,
      .rolled_back = false,
      .connection_lost = false,
      .error = {},
      .sqlstate = {},
  };
}

void StageDesignTableName(const huxerui::State<WorkspaceModel>& workspace, std::uint64_t tab_id,
                          const huxerui::TextEditingValue& value) {
  workspace.Update([&](WorkspaceModel& ws) {
    WorkspaceTab* target = ws.FindTab(tab_id);
    if (target == nullptr || target->kind != WorkspaceTabKind::TableDesign ||
        target->design.committing || target->is_view) {
      return;
    }
    target->design.table_name_input = value;
    const std::string trimmed = detail::DbTrimAscii(value.text);
    if (trimmed == target->design.object.name) {
      target->design.pending_table_name.reset();
    } else {
      target->design.pending_table_name = value.text;
    }
  });
}

void StageDesignColumnCellEdit(const huxerui::State<AppModel>& app,
                               const huxerui::State<WorkspaceModel>& workspace,
                               std::uint64_t tab_id, std::string_view row_id,
                               std::string_view col_id, const std::string& text) {
  const WorkspaceTab* snapshot_tab = workspace.Get().FindTab(tab_id);
  if (snapshot_tab == nullptr || snapshot_tab->kind != WorkspaceTabKind::TableDesign ||
      snapshot_tab->design.committing || snapshot_tab->is_view) {
    return;
  }
  const DbSession* session = detail::DbFindSession(app.Get(), snapshot_tab->session_id);
  const Dialect dialect = session != nullptr ? session->dialect : Dialect::Generic;
  if (session != nullptr && session->read_only) {
    return;
  }

  const std::string trimmed = detail::DbTrimAscii(text);

  if (const auto draft_id = ParseDesignDraftRowId(row_id)) {
    workspace.Update([&](WorkspaceModel& ws) {
      WorkspaceTab* target = ws.FindTab(tab_id);
      if (target == nullptr || target->kind != WorkspaceTabKind::TableDesign ||
          target->design.committing) {
        return;
      }
      PendingAddColumn* add = FindAddColumnMutable(target->design.pending_column_adds, *draft_id);
      if (add == nullptr) {
        return;
      }
      if (col_id == "col_name") {
        add->name = trimmed;
      } else if (col_id == "col_type") {
        add->type = trimmed;
      } else if (col_id == "col_default") {
        add->default_expr = trimmed;
      }
    });
    return;
  }

  const std::size_t col_index = detail::DbParseRowIndex(row_id);
  if (col_index >= snapshot_tab->design.object.columns.size() ||
      snapshot_tab->design.IsColumnPendingDrop(col_index)) {
    return;
  }
  if ((col_id == "col_type" || col_id == "col_default") && dialect == Dialect::Sqlite) {
    return;
  }

  workspace.Update([&](WorkspaceModel& ws) {
    WorkspaceTab* target = ws.FindTab(tab_id);
    if (target == nullptr || target->kind != WorkspaceTabKind::TableDesign ||
        target->design.committing || col_index >= target->design.object.columns.size() ||
        target->design.IsColumnPendingDrop(col_index)) {
      return;
    }
    const ColumnMeta& orig = target->design.object.columns[col_index];
    PendingColumnEdit& edit =
        GetOrCreateColumnEdit(target->design.pending_column_edits, col_index);
    if (col_id == "col_name") {
      if (trimmed == orig.name) {
        edit.name.reset();
      } else {
        edit.name = trimmed;
      }
    } else if (col_id == "col_type") {
      const std::string orig_type = detail::DbTrimAscii(orig.type);
      if (trimmed == orig_type || (orig_type.empty() && trimmed == "ANY")) {
        edit.type.reset();
      } else {
        edit.type = trimmed;
      }
    } else if (col_id == "col_default") {
      const std::string orig_def = detail::DbTrimAscii(orig.default_expr);
      if (trimmed == orig_def) {
        edit.default_expr.reset();
      } else {
        edit.default_expr = trimmed;
      }
    }
    EraseEmptyColumnEdit(target->design.pending_column_edits, col_index);
  });
}

bool ToggleDesignColumnNullable(const huxerui::State<AppModel>& app,
                                const huxerui::State<WorkspaceModel>& workspace,
                                std::uint64_t tab_id, std::string_view row_id) {
  const WorkspaceTab* snapshot_tab = workspace.Get().FindTab(tab_id);
  if (snapshot_tab == nullptr || snapshot_tab->kind != WorkspaceTabKind::TableDesign ||
      snapshot_tab->design.committing || snapshot_tab->is_view) {
    return false;
  }
  const DbSession* session = detail::DbFindSession(app.Get(), snapshot_tab->session_id);
  const Dialect dialect = session != nullptr ? session->dialect : Dialect::Generic;
  if (session != nullptr && session->read_only) {
    return false;
  }

  if (const auto draft_id = ParseDesignDraftRowId(row_id)) {
    bool toggled = false;
    workspace.Update([&](WorkspaceModel& ws) {
      WorkspaceTab* target = ws.FindTab(tab_id);
      if (target == nullptr || target->kind != WorkspaceTabKind::TableDesign ||
          target->design.committing) {
        return;
      }
      PendingAddColumn* add = FindAddColumnMutable(target->design.pending_column_adds, *draft_id);
      if (add == nullptr) {
        return;
      }
      add->nullable = !add->nullable;
      target->design.selected_col_cell = huxerui::DataTableCellId{
          .row_id = std::string(row_id),
          .column_id = "col_nullable",
      };
      toggled = true;
    });
    return toggled;
  }

  if (dialect == Dialect::Sqlite) {
    return false;
  }
  const std::size_t col_index = detail::DbParseRowIndex(row_id);
  if (col_index >= snapshot_tab->design.object.columns.size() ||
      snapshot_tab->design.IsColumnPendingDrop(col_index)) {
    return false;
  }

  bool toggled = false;
  workspace.Update([&](WorkspaceModel& ws) {
    WorkspaceTab* target = ws.FindTab(tab_id);
    if (target == nullptr || target->kind != WorkspaceTabKind::TableDesign ||
        target->design.committing || col_index >= target->design.object.columns.size() ||
        target->design.IsColumnPendingDrop(col_index)) {
      return;
    }
    const ColumnMeta& orig = target->design.object.columns[col_index];
    PendingColumnEdit& edit =
        GetOrCreateColumnEdit(target->design.pending_column_edits, col_index);
    const bool current = edit.nullable.has_value() ? *edit.nullable : orig.nullable;
    const bool next = !current;
    if (next == orig.nullable) {
      edit.nullable.reset();
    } else {
      edit.nullable = next;
    }
    EraseEmptyColumnEdit(target->design.pending_column_edits, col_index);
    target->design.selected_col_cell = huxerui::DataTableCellId{
        .row_id = std::string(row_id),
        .column_id = "col_nullable",
    };
    toggled = true;
  });
  return toggled;
}

bool ToggleDesignColumnDrop(const huxerui::State<WorkspaceModel>& workspace, std::uint64_t tab_id,
                            std::size_t col_index) {
  bool marked = false;
  workspace.Update([&](WorkspaceModel& ws) {
    WorkspaceTab* target = ws.FindTab(tab_id);
    if (target == nullptr || target->kind != WorkspaceTabKind::TableDesign ||
        target->design.committing || target->is_view ||
        col_index >= target->design.object.columns.size()) {
      return;
    }
    auto& drops = target->design.pending_column_drops;
    const auto it = std::ranges::find(drops, col_index);
    if (it != drops.end()) {
      drops.erase(it);
      marked = false;
    } else {
      drops.push_back(col_index);
      marked = true;
    }
  });
  return marked;
}

std::optional<std::uint64_t> AddDesignDraftColumn(const huxerui::State<WorkspaceModel>& workspace,
                                                  std::uint64_t tab_id) {
  std::optional<std::uint64_t> created_id;
  workspace.Update([&](WorkspaceModel& ws) {
    WorkspaceTab* target = ws.FindTab(tab_id);
    if (target == nullptr || target->kind != WorkspaceTabKind::TableDesign ||
        target->design.committing || target->is_view) {
      return;
    }
    PendingAddColumn add;
    add.draft_id = target->design.next_draft_id++;
    add.nullable = true;
    created_id = add.draft_id;
    target->design.pending_column_adds.push_back(std::move(add));
    target->design.selected_col_cell = huxerui::DataTableCellId{
        .row_id = "draft:" + std::to_string(*created_id),
        .column_id = "col_name",
    };
  });
  return created_id;
}

bool RemoveDesignDraftColumn(const huxerui::State<WorkspaceModel>& workspace, std::uint64_t tab_id,
                             std::uint64_t draft_id) {
  bool removed = false;
  const std::string draft_row_id = "draft:" + std::to_string(draft_id);
  workspace.Update([&](WorkspaceModel& ws) {
    WorkspaceTab* target = ws.FindTab(tab_id);
    if (target == nullptr || target->kind != WorkspaceTabKind::TableDesign ||
        target->design.committing) {
      return;
    }
    const std::size_t before = target->design.pending_column_adds.size();
    std::erase_if(target->design.pending_column_adds, [draft_id](const PendingAddColumn& add) {
      return add.draft_id == draft_id;
    });
    if (target->design.pending_column_adds.size() != before) {
      removed = true;
      if (target->design.selected_col_cell.has_value() &&
          target->design.selected_col_cell->row_id == draft_row_id) {
        target->design.selected_col_cell.reset();
      }
    }
  });
  return removed;
}

bool RollbackDesignChanges(const huxerui::State<WorkspaceModel>& workspace, std::uint64_t tab_id) {
  bool cleared = false;
  workspace.Update([&](WorkspaceModel& ws) {
    WorkspaceTab* target = ws.FindTab(tab_id);
    if (target == nullptr || target->kind != WorkspaceTabKind::TableDesign ||
        target->design.committing || !target->design.HasPendingChanges()) {
      return;
    }
    target->design.ClearPendingChanges();
    target->design.error.clear();
    ++target->design.snapshot_version;
    cleared = true;
  });
  return cleared;
}

void RequestLoadTableDesign(const huxerui::State<AppModel>& app,
                            const huxerui::State<WorkspaceModel>& workspace,
                            const huxerui::TaskScope& tasks, std::uint64_t tab_id, NotifyFn notify,
                            std::optional<DbObject> override_object) {
  const WorkspaceTab* tab = workspace.Get().FindTab(tab_id);
  if (tab == nullptr || tab->kind != WorkspaceTabKind::TableDesign) {
    return;
  }
  const DbSession* session = detail::DbFindSession(app.Get(), tab->session_id);
  if (session == nullptr || !session->session || session->session->IsClosed()) {
    workspace.Update([&](WorkspaceModel& ws) {
      if (WorkspaceTab* target = ws.FindTab(tab_id);
          target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
        target->design.loading = false;
        target->design.error = std::string(Tr("Connection is closed", "连接已关闭"));
      }
    });
    return;
  }

  const std::shared_ptr<AdbcSession> adbc = session->session;
  const std::uint64_t session_id = session->id;
  const DbObject target_obj =
      override_object.has_value() ? *override_object : tab->design.object;

  workspace.Update([&](WorkspaceModel& ws) {
    if (WorkspaceTab* target = ws.FindTab(tab_id);
        target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
      target->design.loading = true;
      target->design.error.clear();
    }
  });

  tasks.Launch([app, workspace, tasks, notify = std::move(notify), adbc, session_id, tab_id,
                target_obj]() mutable -> huxerui::Task<void> {
    TableDesignSnapshot loaded = co_await adbc->sequence.Run(
        [adbc, target_obj](std::stop_token) { return LoadTableDesignBlocking(*adbc, target_obj); });

    if (loaded.connection_lost) {
      workspace.Update([&](WorkspaceModel& ws) {
        if (WorkspaceTab* target = ws.FindTab(tab_id);
            target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
          target->design.loading = false;
        }
      });
      HandleSessionDisconnected(app, workspace, tasks, session_id, loaded.error, notify);
      co_return;
    }

    if (!loaded.error.empty() && loaded.object.columns.empty()) {
      workspace.Update([&](WorkspaceModel& ws) {
        if (WorkspaceTab* target = ws.FindTab(tab_id);
            target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
          target->design.loading = false;
          target->design.loaded = true;
          target->design.error = loaded.error;
        }
      });
      if (IsSchemaStaleError(loaded.error)) {
        ScheduleMaintenanceRefresh(app, workspace, tasks, session_id, notify);
      }
      co_return;
    }

    workspace.Update([&](WorkspaceModel& ws) {
      WorkspaceTab* target = ws.FindTab(tab_id);
      if (target == nullptr || target->kind != WorkspaceTabKind::TableDesign ||
          target->session_id != session_id) {
        return;
      }
      target->design.loading = false;
      target->design.loaded = true;
      target->design.error.clear();
      target->design.object = loaded.object;
      target->design.triggers = std::move(loaded.triggers);
      target->design.ddl = std::move(loaded.ddl);
      target->design_object = loaded.object;
      if (!target->design.HasPendingTableRename()) {
        target->design.table_name_input =
            huxerui::TextEditingValue::FromText(loaded.object.name);
      }
      if (target->design.selected_col_cell.has_value() &&
          !target->design.selected_col_cell->row_id.starts_with("draft:")) {
        const std::size_t col_idx =
            detail::DbParseRowIndex(target->design.selected_col_cell->row_id);
        if (col_idx >= target->design.object.columns.size()) {
          target->design.selected_col_cell.reset();
        }
      }
      if (target->design.selected_trigger_idx < 0 ||
          static_cast<std::size_t>(target->design.selected_trigger_idx) >=
              target->design.triggers.size()) {
        target->design.selected_trigger_idx = -1;
        target->design.selected_trigger_cell.reset();
      }
      ++target->design.snapshot_version;
    });
  });
}

void RequestCommitTableDesign(const huxerui::State<AppModel>& app,
                              const huxerui::State<WorkspaceModel>& workspace,
                              const huxerui::TaskScope& tasks, std::uint64_t tab_id,
                              NotifyFn notify) {
  const WorkspaceTab* tab = workspace.Get().FindTab(tab_id);
  if (tab == nullptr || tab->kind != WorkspaceTabKind::TableDesign ||
      !tab->design.HasPendingChanges() || tab->design.committing || tab->is_view) {
    return;
  }
  const DbSession* session = detail::DbFindSession(app.Get(), tab->session_id);
  if (session == nullptr || !session->session || session->session->IsClosed()) {
    if (session != nullptr) {
      HandleSessionDisconnected(app, workspace, tasks, tab->session_id, {}, notify);
    } else if (notify) {
      notify(std::string(Tr("Connection is closed", "连接已关闭")));
    }
    return;
  }
  if (session->read_only || session->session->read_only) {
    if (notify) {
      notify(ReadOnlyWriteBlockedMessage());
    }
    return;
  }

  const std::shared_ptr<AdbcSession> adbc = session->session;
  const std::uint64_t session_id = session->id;
  const Dialect dialect = session->dialect;
  const DbObject orig_obj = tab->design.object;

  const TableDesignSqlPlan plan = BuildTableDesignSqlPlan(
      dialect, orig_obj, tab->design.pending_table_name, tab->design.pending_column_edits,
      tab->design.pending_column_drops, tab->design.pending_column_adds);
  if (!plan.Valid()) {
    const std::string err_msg = plan.errors.front();
    workspace.Update([&](WorkspaceModel& ws) {
      if (WorkspaceTab* target = ws.FindTab(tab_id);
          target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
        target->design.error = err_msg;
      }
    });
    if (notify) {
      notify(err_msg);
    }
    return;
  }
  if (plan.statements.empty()) {
    return;
  }

  workspace.Update([&](WorkspaceModel& ws) {
    if (WorkspaceTab* target = ws.FindTab(tab_id);
        target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
      target->design.committing = true;
      target->design.error.clear();
    }
  });

  tasks.Launch([app, workspace, tasks, notify = std::move(notify), adbc, session_id, dialect,
                tab_id, orig_obj, statements = plan.statements,
                renamed_table = plan.renamed_table]() mutable -> huxerui::Task<void> {
    SchemaCommitResult res = co_await adbc->sequence.Run(
        [adbc, statements = std::move(statements)](std::stop_token) {
          return CommitTableDesignBlocking(*adbc, statements);
        });

    if (res.connection_lost) {
      workspace.Update([&](WorkspaceModel& ws) {
        if (WorkspaceTab* target = ws.FindTab(tab_id);
            target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
          target->design.committing = false;
        }
      });
      HandleSessionDisconnected(app, workspace, tasks, session_id, res.error, notify);
      co_return;
    }

    if (!res.error.empty()) {
      workspace.Update([&](WorkspaceModel& ws) {
        if (WorkspaceTab* target = ws.FindTab(tab_id);
            target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
          target->design.committing = false;
          target->design.error = res.error;
        }
      });
      if (notify) {
        notify(TrFmt("Failed to update table: {0}", "修改表结构失败: {0}", {res.error}));
      }
      if (IsSchemaStaleError(res.error, res.sqlstate)) {
        ScheduleMaintenanceRefresh(app, workspace, tasks, session_id, notify);
      }
      co_return;
    }

    const std::string old_name = orig_obj.name;
    std::string next_name = old_name;
    DbObject updated = orig_obj;
    if (renamed_table.has_value() && !renamed_table->empty()) {
      next_name = *renamed_table;
      updated.name = next_name;
    }
    const std::string cur_schema =
        orig_obj.db_schema.empty() ? ObjectDatabaseName(dialect, orig_obj) : orig_obj.db_schema;

    workspace.Update([&](WorkspaceModel& ws) {
      if (WorkspaceTab* target = ws.FindTab(tab_id);
          target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
        target->design.committing = false;
        target->design.error.clear();
        target->design.object = updated;
        target->design.ClearPendingChanges();
        target->design_object = updated;
        ++target->design.snapshot_version;
      }
      if (renamed_table.has_value() && !renamed_table->empty()) {
        for (WorkspaceTab& wtab : ws.tabs) {
          if (wtab.session_id == session_id && wtab.object_name == old_name &&
              (wtab.object_schema == orig_obj.db_schema || wtab.object_schema == cur_schema) &&
              !wtab.is_view) {
            const std::string disp =
                cur_schema.empty() ? next_name : (cur_schema + "." + next_name);
            if (wtab.kind == WorkspaceTabKind::Table) {
              wtab.object_name = next_name;
              wtab.table.object = next_name;
              wtab.title = disp;
            } else if (wtab.kind == WorkspaceTabKind::TableDesign) {
              wtab.object_name = next_name;
              wtab.design_object.name = next_name;
              wtab.design_display_label = disp;
              wtab.title = TrFmt("Design · {0}", "表结构 · {0}", {disp});
            }
          }
        }
      }
    });

    if (renamed_table.has_value() && !renamed_table->empty()) {
      const WorkspaceModel& ws_now = workspace.Get();
      app.Update([&ws_now](AppModel& model) { detail::DbSyncAppFromActiveTab(model, ws_now); });
    }

    RefreshSessionObjects(app, workspace, tasks, session_id, notify, false);

    std::vector<std::tuple<std::uint64_t, std::int64_t, std::optional<huxerui::DataTableSort>,
                           std::string>>
        tabs_info;
    for (const WorkspaceTab& wtab : workspace.Get().tabs) {
      if (wtab.kind == WorkspaceTabKind::Table && wtab.session_id == session_id &&
          wtab.object_name == next_name &&
          (wtab.object_schema == orig_obj.db_schema || wtab.object_schema == cur_schema) &&
          !wtab.is_view && !wtab.table.HasPendingChanges()) {
        tabs_info.emplace_back(wtab.id, wtab.table.page, wtab.table.sort, wtab.table.filter);
      }
    }
    for (auto& [tid, pg, srt, flt] : tabs_info) {
      RequestLoadTable(app, workspace, tasks, tid, pg, srt, std::move(flt), false, notify);
    }

    RequestLoadTableDesign(app, workspace, tasks, tab_id, notify, updated);
    if (notify) {
      notify(std::string(Tr("Table updated", "表结构已更新")));
    }
  });
}

} // namespace dbpp
