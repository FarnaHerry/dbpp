#include "ui/ui_common.h"

#include <algorithm>
#include <cctype>

namespace dbpp {

using namespace huxerui;
using namespace dbpp::ui;

bool HasLikelySqlParameters(std::string_view sql) {
  bool in_single = false;
  bool in_double = false;
  for (std::size_t i = 0; i < sql.size(); ++i) {
    const char ch = sql[i];
    if (in_single) {
      if (ch == '\'') in_single = false;
      continue;
    }
    if (in_double) {
      if (ch == '"') in_double = false;
      continue;
    }
    if (ch == '-' && i + 1 < sql.size() && sql[i + 1] == '-') {
      while (i < sql.size() && sql[i] != '\n') ++i;
      continue;
    }
    if (ch == '/' && i + 1 < sql.size() && sql[i + 1] == '*') {
      i += 2;
      while (i + 1 < sql.size() && !(sql[i] == '*' && sql[i + 1] == '/')) ++i;
      continue;
    }
    if (ch == '\'') {
      in_single = true;
      continue;
    }
    if (ch == '"') {
      in_double = true;
      continue;
    }
    if (ch == '?') {
      return true;
    }
    if (ch == '$' && i + 1 < sql.size() &&
        std::isdigit(static_cast<unsigned char>(sql[i + 1]))) {
      return true;
    }
  }
  return false;
}

namespace {

struct SqlTabSessionContext {
  std::shared_ptr<AdbcSession> adbc;
  bool session_found = false;
  bool is_redis = false;
  bool read_only = false;
  Dialect dialect = Dialect::Generic;
  std::string target_database;
};

SqlTabSessionContext ResolveSqlTabSession(const AppModel& app_model, const WorkspaceTab& cur_tab,
                                          bool from_editor) {
  SqlTabSessionContext ctx;
  ctx.target_database = TrimmedSql(
      from_editor
          ? cur_tab.sql.target_database
          : (cur_tab.sql.last_database.empty() ? cur_tab.sql.target_database
                                               : cur_tab.sql.last_database));
  for (const DbSession& open : app_model.sessions) {
    if (open.id == cur_tab.session_id) {
      ctx.session_found = true;
      ctx.adbc = open.session;
      ctx.dialect = open.dialect;
      ctx.is_redis = (open.dialect == Dialect::Redis);
      ctx.read_only = open.read_only || (ctx.adbc && ctx.adbc->read_only);
      if (ctx.target_database.empty()) {
        ctx.target_database = DefaultSessionDatabase(open);
      }
      break;
    }
  }
  return ctx;
}

std::shared_ptr<QueryResult> BuildQueryResultAndWidths(
    AdbcQueryResult& result, std::unordered_map<std::string, float>& out_widths) {
  auto query = std::make_shared<QueryResult>();
  query->columns = std::move(result.columns);
  query->snapshot =
      std::make_shared<const GridSnapshot>(GridSnapshot{.rows = std::move(result.rows)});
  query->truncated = result.truncated;
  out_widths.clear();
  out_widths.reserve(query->columns.size());
  for (std::size_t i = 0; i < query->columns.size(); ++i) {
    out_widths.emplace("result-" + std::to_string(i),
                       ComputeAutoColumnWidth(query->columns[i], i, query->snapshot.get()));
  }
  return query;
}

std::string FormatReturnedRowsStatus(const LocalizedCatalog& loc, std::size_t rows,
                                     bool truncated, bool paginated) {
  if (paginated) {
    return loc.Fmt(truncated ? app::strings::sql_returned_rows_page_more
                             : app::strings::sql_returned_rows_page,
                   rows);
  }
  return loc.Fmt(truncated ? app::strings::sql_returned_rows_truncated
                           : app::strings::sql_returned_rows,
                 rows);
}

void RunSingleSqlTabStatement(
    const State<AppModel>& app, const State<WorkspaceModel>& workspace, std::uint64_t tab_id,
    const TaskScope& tasks, NotifyFn notify, const LocalizedCatalog& loc,
    const std::shared_ptr<AdbcSession>& adbc, std::uint64_t session_id, Dialect session_dialect,
    bool session_is_redis, std::string text, std::string target_database,
    std::int64_t active_limit, std::int64_t clamped_page, bool from_editor,
    std::vector<PreparedParamValue> bound_params) {
  tasks.Launch([app, workspace, tab_id, tasks, notify, adbc, session_id, session_dialect,
                session_is_redis, text = std::move(text),
                target_database = std::move(target_database), active_limit, clamped_page,
                from_editor, loc, bound_params = std::move(bound_params)]() mutable -> Task<void> {
    if (session_is_redis || IsSqlReadStatement(text)) {
      const SqlLimitRewriteResult rewritten =
          (session_is_redis || !bound_params.empty())
              ? SqlLimitRewriteResult{}
              : ApplyImplicitSqlLimit(session_dialect, text, active_limit, clamped_page);
      const std::string exec_sql = rewritten.applied ? rewritten.sql : text;
      const std::size_t max_rows =
          session_is_redis
              ? kMaxQueryRows
              : (rewritten.applied
                     ? static_cast<std::size_t>(rewritten.effective_limit)
                     : std::max<std::size_t>(kMaxQueryRows,
                                             static_cast<std::size_t>(active_limit)));
      AdbcQueryResult result =
          !bound_params.empty()
              ? co_await ExecutePreparedQueryAsync(adbc, exec_sql, std::move(bound_params), true,
                                                   max_rows, target_database)
              : co_await ExecuteQueryAsync(adbc, exec_sql, true, max_rows, target_database);
      if (result.connection_lost) {
        const std::string message = result.error;
        workspace.Update([tab_id](WorkspaceModel& ws) {
          if (WorkspaceTab* target = ws.FindTab(tab_id)) {
            target->sql.running = false;
            target->sql.error.clear();
            target->sql.status.clear();
          }
        });
        HandleSessionDisconnected(app, workspace, tasks, session_id, message, notify);
        co_return;
      }
      if (!result.error.empty()) {
        const std::string message = result.error;
        const std::int64_t elapsed_us = result.elapsed_us;
        workspace.Update([tab_id, exec_sql, elapsed_us](WorkspaceModel& ws) {
          if (WorkspaceTab* target = ws.FindTab(tab_id)) {
            target->sql.last_executed_sql = exec_sql;
            target->sql.last_elapsed_us = elapsed_us;
            target->sql.running = false;
            target->sql.error.clear();
            target->sql.status.clear();
          }
        });
        if (notify) {
          if (result.cancelled) {
            notify(loc.Get(app::strings::sql_cancelled));
          } else {
            notify(loc.Fmt(session_is_redis ? app::strings::sql_cmd_failed
                                            : app::strings::sql_query_failed,
                           message));
          }
        }
        if (!result.cancelled && IsSchemaStaleError(message, result.sqlstate)) {
          ScheduleMaintenanceRefresh(app, workspace, tasks, session_id, notify);
        }
        co_return;
      }
      std::unordered_map<std::string, float> auto_widths;
      auto query = BuildQueryResultAndWidths(result, auto_widths);
      const std::int64_t elapsed_us = result.elapsed_us;
      const std::size_t rows = query->snapshot->rows.size();
      const std::string returned_status =
          FormatReturnedRowsStatus(loc, rows, query->truncated, rewritten.applied);
      const std::string redis_current_db =
          (session_is_redis && adbc && adbc->redis)
              ? ("db" + std::to_string(adbc->redis->CurrentDb()))
              : std::string{};
      workspace.Update([tab_id, query, returned_status, redis_current_db, rewritten, active_limit,
                        clamped_page, from_editor, text, exec_sql, elapsed_us, target_database,
                        auto_widths = std::move(auto_widths)](WorkspaceModel& ws) mutable {
        if (WorkspaceTab* target = ws.FindTab(tab_id)) {
          query->id = target->sql.next_result_id++;
          const bool keep_widths = !from_editor && target->sql.result &&
                                   target->sql.batch_results.empty() &&
                                   target->sql.result->columns == query->columns;
          target->sql.batch_results.clear();
          target->sql.batch_summary.reset();
          target->sql.batch_summary_widths.clear();
          target->sql.active_batch_tab = 0;
          target->sql.result = query;
          if (!keep_widths) {
            target->sql.column_widths = std::move(auto_widths);
          }
          target->sql.page_size = active_limit;
          target->sql.page = rewritten.applied ? clamped_page : 0;
          target->sql.paginated = rewritten.applied;
          target->sql.has_next_page = rewritten.applied && query->truncated;
          target->sql.last_sql = rewritten.applied ? text : std::string{};
          target->sql.last_database = rewritten.applied ? target_database : std::string{};
          target->sql.last_executed_sql = exec_sql;
          target->sql.last_elapsed_us = elapsed_us;
          target->sql.running = false;
          target->sql.error.clear();
          target->sql.status = returned_status;
          if (!redis_current_db.empty()) {
            target->sql.target_database = redis_current_db;
          }
        }
      });
      if (session_is_redis && !IsReadStatement(Dialect::Redis, text)) {
        RefreshSessionObjects(app, workspace, tasks, session_id, notify, false);
      }
      co_return;
    }

    AdbcQueryResult executed =
        !bound_params.empty()
            ? co_await ExecutePreparedQueryAsync(adbc, text, std::move(bound_params), false, 0,
                                                 target_database)
            : co_await ExecuteQueryAsync(adbc, text, false, 0, target_database);
    if (executed.connection_lost) {
      const std::string message = executed.error;
      workspace.Update([tab_id](WorkspaceModel& ws) {
        if (WorkspaceTab* target = ws.FindTab(tab_id)) {
          target->sql.running = false;
          target->sql.error.clear();
          target->sql.status.clear();
        }
      });
      HandleSessionDisconnected(app, workspace, tasks, session_id, message, notify);
      co_return;
    }
    if (!executed.error.empty()) {
      const std::string message = executed.error;
      const std::int64_t elapsed_us = executed.elapsed_us;
      workspace.Update([tab_id, text, elapsed_us](WorkspaceModel& ws) {
        if (WorkspaceTab* target = ws.FindTab(tab_id)) {
          target->sql.last_executed_sql = text;
          target->sql.last_elapsed_us = elapsed_us;
          target->sql.running = false;
          target->sql.error.clear();
          target->sql.status.clear();
        }
      });
      if (notify) {
        notify(loc.Fmt(app::strings::sql_query_failed, message));
      }
      if (IsSchemaStaleError(message, executed.sqlstate)) {
        ScheduleMaintenanceRefresh(app, workspace, tasks, session_id, notify);
      }
      co_return;
    }

    const std::int64_t elapsed_us = executed.elapsed_us;
    const std::string done_status =
        executed.affected >= 0
            ? loc.Fmt(app::strings::sql_affected_rows, executed.affected)
            : loc.Get(app::strings::sql_exec_done);
    workspace.Update([tab_id, done_status, text, elapsed_us](WorkspaceModel& ws) {
      if (WorkspaceTab* target = ws.FindTab(tab_id)) {
        target->sql.batch_results.clear();
        target->sql.batch_summary.reset();
        target->sql.batch_summary_widths.clear();
        target->sql.active_batch_tab = 0;
        target->sql.result.reset();
        target->sql.column_widths.clear();
        target->sql.page = 0;
        target->sql.paginated = false;
        target->sql.has_next_page = false;
        target->sql.last_sql.clear();
        target->sql.last_database.clear();
        target->sql.last_executed_sql = text;
        target->sql.last_elapsed_us = elapsed_us;
        target->sql.running = false;
        target->sql.error.clear();
        target->sql.status = done_status;
      }
    });
    RefreshSessionObjects(app, workspace, tasks, session_id, notify, false);
    if (notify) {
      notify(loc.Fmt(app::strings::sql_toast_affected, executed.affected));
    }
  });
}

void RunBatchSqlTabStatements(
    const State<AppModel>& app, const State<WorkspaceModel>& workspace, std::uint64_t tab_id,
    const TaskScope& tasks, NotifyFn notify, const LocalizedCatalog& loc,
    const std::shared_ptr<AdbcSession>& adbc, std::uint64_t session_id, Dialect session_dialect,
    bool session_is_redis, std::vector<std::string> statements, std::string target_database,
    std::int64_t active_limit) {
  tasks.Launch([app, workspace, tab_id, tasks, notify, adbc, session_id, session_dialect,
                session_is_redis, statements = std::move(statements),
                target_database = std::move(target_database), active_limit,
                loc]() mutable -> Task<void> {
    std::vector<SqlBatchResultItem> items;
    std::vector<std::shared_ptr<QueryResult>> mutable_queries;
    items.reserve(statements.size());
    mutable_queries.reserve(statements.size());

    std::int64_t total_elapsed_us = 0;
    std::int64_t total_affected = 0;
    bool any_affected_known = false;
    bool any_write_executed = false;
    std::size_t failed_index = 0;
    std::string failed_message;
    std::string failed_sqlstate;
    bool was_cancelled = false;
    std::size_t last_rows_item_idx = std::string::npos;

    for (std::size_t idx = 0; idx < statements.size(); ++idx) {
      const std::string& stmt = statements[idx];
      const bool want_rows = session_is_redis || IsSqlReadStatement(stmt);
      std::string exec_sql = stmt;
      AdbcQueryResult res;
      if (want_rows) {
        const SqlLimitRewriteResult rewritten =
            session_is_redis
                ? SqlLimitRewriteResult{}
                : ApplyImplicitSqlLimit(session_dialect, stmt, active_limit, 0);
        if (rewritten.applied) {
          exec_sql = rewritten.sql;
        }
        const std::size_t max_rows =
            session_is_redis
                ? kMaxQueryRows
                : (rewritten.applied
                       ? static_cast<std::size_t>(rewritten.effective_limit)
                       : std::max<std::size_t>(kMaxQueryRows,
                                               static_cast<std::size_t>(active_limit)));
        res = co_await ExecuteQueryAsync(adbc, exec_sql, true, max_rows, target_database);
        if (res.connection_lost) {
          const std::string message = res.error;
          workspace.Update([tab_id](WorkspaceModel& ws) {
            if (WorkspaceTab* target = ws.FindTab(tab_id)) {
              target->sql.running = false;
              target->sql.error.clear();
              target->sql.status.clear();
            }
          });
          HandleSessionDisconnected(app, workspace, tasks, session_id, message, notify);
          co_return;
        }
        total_elapsed_us += std::max<std::int64_t>(0, res.elapsed_us);
        if (!res.error.empty()) {
          SqlBatchResultItem item;
          item.index = idx + 1;
          item.sql = stmt;
          item.executed_sql = exec_sql;
          item.elapsed_us = res.elapsed_us;
          item.error = res.error;
          item.status = loc.Fmt(app::strings::sql_batch_status_failed, res.error);
          items.push_back(std::move(item));
          mutable_queries.push_back(nullptr);
          failed_index = idx + 1;
          failed_message = res.error;
          failed_sqlstate = res.sqlstate;
          was_cancelled = res.cancelled;
          break;
        }
        any_write_executed |= !IsPureReadQuery(session_dialect, stmt);
        if (res.affected >= 0) {
          total_affected += res.affected;
          any_affected_known = true;
        }
        SqlBatchResultItem item;
        item.index = idx + 1;
        item.sql = stmt;
        item.executed_sql = exec_sql;
        item.affected = res.affected;
        item.elapsed_us = res.elapsed_us;
        if (!res.columns.empty()) {
          auto query = BuildQueryResultAndWidths(res, item.column_widths);
          const std::size_t rows = query->snapshot->rows.size();
          item.has_rows = true;
          item.status = FormatReturnedRowsStatus(loc, rows, query->truncated, rewritten.applied);
          item.result = query;
          mutable_queries.push_back(std::move(query));
          last_rows_item_idx = items.size();
        } else {
          item.status = res.affected >= 0
                            ? loc.Fmt(app::strings::sql_affected_rows, res.affected)
                            : loc.Get(app::strings::sql_exec_done);
          mutable_queries.push_back(nullptr);
        }
        items.push_back(std::move(item));
      } else {
        res = co_await ExecuteQueryAsync(adbc, exec_sql, false, 0, target_database);
        if (res.connection_lost) {
          const std::string message = res.error;
          workspace.Update([tab_id](WorkspaceModel& ws) {
            if (WorkspaceTab* target = ws.FindTab(tab_id)) {
              target->sql.running = false;
              target->sql.error.clear();
              target->sql.status.clear();
            }
          });
          HandleSessionDisconnected(app, workspace, tasks, session_id, message, notify);
          co_return;
        }
        total_elapsed_us += std::max<std::int64_t>(0, res.elapsed_us);
        if (!res.error.empty()) {
          SqlBatchResultItem item;
          item.index = idx + 1;
          item.sql = stmt;
          item.executed_sql = exec_sql;
          item.elapsed_us = res.elapsed_us;
          item.error = res.error;
          item.status = loc.Fmt(app::strings::sql_batch_status_failed, res.error);
          items.push_back(std::move(item));
          mutable_queries.push_back(nullptr);
          failed_index = idx + 1;
          failed_message = res.error;
          failed_sqlstate = res.sqlstate;
          was_cancelled = res.cancelled;
          break;
        }
        any_write_executed = true;
        if (res.affected >= 0) {
          total_affected += res.affected;
          any_affected_known = true;
        }
        SqlBatchResultItem item;
        item.index = idx + 1;
        item.sql = stmt;
        item.executed_sql = exec_sql;
        item.affected = res.affected;
        item.elapsed_us = res.elapsed_us;
        item.status = res.affected >= 0
                          ? loc.Fmt(app::strings::sql_affected_rows, res.affected)
                          : loc.Get(app::strings::sql_exec_done);
        items.push_back(std::move(item));
        mutable_queries.push_back(nullptr);
      }
    }

    auto summary = std::make_shared<QueryResult>();
    summary->columns = {
        loc.Get(app::strings::sql_batch_col_stmt),
        loc.Get(app::strings::sql_batch_col_status),
        loc.Get(app::strings::sql_batch_col_affected),
        loc.Get(app::strings::sql_batch_col_elapsed),
    };
    std::vector<GridRow> summary_rows;
    summary_rows.reserve(items.size());
    for (const SqlBatchResultItem& item : items) {
      GridRow row;
      row.values = {
          CellValue{.text = CompactSqlPreview(item.sql, 120)},
          CellValue{.text = item.status},
          item.affected >= 0 ? CellValue{.text = std::to_string(item.affected)}
                             : CellValue{.text = {}, .is_null = true},
          CellValue{.text = FormatExecutionDuration(item.elapsed_us)},
      };
      summary_rows.push_back(std::move(row));
    }
    summary->snapshot = std::make_shared<const GridSnapshot>(GridSnapshot{.rows = std::move(summary_rows)});
    std::unordered_map<std::string, float> summary_widths;
    summary_widths.reserve(summary->columns.size());
    for (std::size_t c = 0; c < summary->columns.size(); ++c) {
      summary_widths.emplace("result-" + std::to_string(c),
                             ComputeAutoColumnWidth(summary->columns[c], c, summary->snapshot.get()));
    }

    const std::size_t default_tab =
        (failed_index == 0 && last_rows_item_idx != std::string::npos) ? (last_rows_item_idx + 1) : 0;
    const std::string batch_status =
        failed_index > 0
            ? (was_cancelled ? loc.Get(app::strings::sql_cancelled)
                             : loc.Fmt(app::strings::sql_batch_failed, failed_index, failed_message))
            : (any_affected_known
                   ? loc.Fmt(app::strings::sql_batch_done_affected, items.size(), total_affected)
                   : loc.Fmt(app::strings::sql_batch_done, items.size()));
    const std::string redis_current_db =
        (session_is_redis && adbc && adbc->redis)
            ? ("db" + std::to_string(adbc->redis->CurrentDb()))
            : std::string{};

    workspace.Update([tab_id, items = std::move(items), mutable_queries = std::move(mutable_queries),
                      summary, summary_widths = std::move(summary_widths), default_tab,
                      batch_status, total_elapsed_us, redis_current_db, active_limit](
                         WorkspaceModel& ws) mutable {
      if (WorkspaceTab* target = ws.FindTab(tab_id)) {
        summary->id = target->sql.next_result_id++;
        for (const auto& q : mutable_queries) {
          if (q) {
            q->id = target->sql.next_result_id++;
          }
        }
        target->sql.batch_results = std::move(items);
        target->sql.batch_summary = summary;
        target->sql.batch_summary_widths = std::move(summary_widths);
        target->sql.active_batch_tab = default_tab;
        if (default_tab > 0 && default_tab <= target->sql.batch_results.size()) {
          const SqlBatchResultItem& active_item = target->sql.batch_results[default_tab - 1];
          target->sql.result = active_item.result;
          target->sql.column_widths = active_item.column_widths;
          target->sql.last_executed_sql = active_item.executed_sql;
          target->sql.last_elapsed_us = active_item.elapsed_us;
        } else {
          target->sql.result = summary;
          target->sql.column_widths = target->sql.batch_summary_widths;
          target->sql.last_executed_sql =
              !target->sql.batch_results.empty() ? target->sql.batch_results.front().sql : std::string{};
          target->sql.last_elapsed_us = total_elapsed_us;
        }
        target->sql.page_size = active_limit;
        target->sql.page = 0;
        target->sql.paginated = false;
        target->sql.has_next_page = false;
        target->sql.last_sql.clear();
        target->sql.last_database.clear();
        target->sql.running = false;
        target->sql.error.clear();
        target->sql.status = batch_status;
        if (!redis_current_db.empty()) {
          target->sql.target_database = redis_current_db;
        }
      }
    });

    if (any_write_executed) {
      RefreshSessionObjects(app, workspace, tasks, session_id, notify, false);
    }
    if (failed_index > 0) {
      if (notify) {
        if (was_cancelled) {
          notify(loc.Get(app::strings::sql_cancelled));
        } else {
          notify(loc.Fmt(app::strings::sql_batch_failed, failed_index, failed_message));
        }
      }
      if (!was_cancelled && IsSchemaStaleError(failed_message, failed_sqlstate)) {
        ScheduleMaintenanceRefresh(app, workspace, tasks, session_id, notify);
      }
    }
  });
}

} // namespace

void ExecuteSqlTabStatements(const State<AppModel>& app, const State<WorkspaceModel>& workspace,
                             const std::shared_ptr<SettingsModel>& settings, std::uint64_t tab_id,
                             const TaskScope& tasks, NotifyFn notify, const LocalizedCatalog& loc,
                             std::vector<std::string> statements, std::int64_t requested_page,
                             std::int64_t override_page_size, bool from_editor,
                             std::vector<PreparedParamValue> bound_params) {
  const WorkspaceTab* cur_tab = workspace.Get().FindTab(tab_id);
  if (cur_tab == nullptr || cur_tab->kind != WorkspaceTabKind::Sql) {
    return;
  }
  if (!from_editor && !cur_tab->sql.paginated) {
    return;
  }
  std::vector<std::string> clean_stmts;
  clean_stmts.reserve(statements.size());
  for (std::string& raw : statements) {
    std::string trimmed = TrimmedSql(raw);
    if (!trimmed.empty()) {
      clean_stmts.push_back(std::move(trimmed));
    }
  }
  if (clean_stmts.empty()) {
    return;
  }

  const SqlTabSessionContext ctx = ResolveSqlTabSession(app.Get(), *cur_tab, from_editor);
  if (!ctx.adbc || ctx.adbc->IsClosed()) {
    if (ctx.session_found) {
      HandleSessionDisconnected(app, workspace, tasks, cur_tab->session_id, {}, notify);
    } else if (notify) {
      notify(loc.Get(app::strings::toast_connection_closed));
    }
    return;
  }
  if (ctx.read_only) {
    for (const std::string& stmt : clean_stmts) {
      if (!IsPureReadQuery(ctx.dialect, stmt)) {
        if (notify) {
          notify(loc.Get(app::strings::toast_readonly_blocked));
        }
        return;
      }
    }
  }

  const std::int64_t configured_limit =
      settings ? settings->default_page_size.Get() : kDefaultPageSize;
  const std::int64_t active_limit =
      override_page_size > 0
          ? std::clamp(override_page_size, kMinPageSize, kMaxPageSize)
          : (cur_tab->sql.page_size > 0 ? cur_tab->sql.page_size : configured_limit);
  const std::int64_t clamped_page =
      from_editor ? 0 : std::max<std::int64_t>(0, requested_page);

  const std::string running_status = loc.Get(app::strings::sql_running);
  workspace.Update([tab_id, running_status, active_limit](WorkspaceModel& ws) {
    if (WorkspaceTab* target = ws.FindTab(tab_id)) {
      target->sql.page_size = active_limit;
      target->sql.running = true;
      target->sql.error.clear();
      target->sql.status = running_status;
    }
  });

  if (clean_stmts.size() == 1) {
    RunSingleSqlTabStatement(app, workspace, tab_id, tasks, std::move(notify), loc, ctx.adbc,
                             cur_tab->session_id, ctx.dialect, ctx.is_redis,
                             std::move(clean_stmts.front()), ctx.target_database, active_limit,
                             clamped_page, from_editor, std::move(bound_params));
    return;
  }

  RunBatchSqlTabStatements(app, workspace, tab_id, tasks, std::move(notify), loc, ctx.adbc,
                           cur_tab->session_id, ctx.dialect, ctx.is_redis,
                           std::move(clean_stmts), ctx.target_database, active_limit);
}

void ExecuteSqlTabQuery(const State<AppModel>& app, const State<WorkspaceModel>& workspace,
                        const std::shared_ptr<SettingsModel>& settings, std::uint64_t tab_id,
                        const TaskScope& tasks, NotifyFn notify, const LocalizedCatalog& loc,
                        std::int64_t requested_page, bool from_editor,
                        std::int64_t override_page_size,
                        std::vector<PreparedParamValue> bound_params) {
  const WorkspaceTab* cur_tab = workspace.Get().FindTab(tab_id);
  if (cur_tab == nullptr || cur_tab->kind != WorkspaceTabKind::Sql) {
    return;
  }
  if (!from_editor && !cur_tab->sql.paginated) {
    return;
  }
  std::vector<std::string> statements;
  if (!from_editor) {
    std::string text = TrimmedSql(cur_tab->sql.last_sql);
    if (!text.empty()) {
      statements.push_back(std::move(text));
    }
  } else {
    Dialect dialect = Dialect::Generic;
    for (const DbSession& open : app.Get().sessions) {
      if (open.id == cur_tab->session_id) {
        dialect = open.dialect;
        break;
      }
    }
    for (SqlStatementSpan& span : SplitExecutableScriptSpans(cur_tab->sql.editor.text, dialect)) {
      if (!span.sql.empty()) {
        statements.push_back(std::move(span.sql));
      }
    }
  }
  ExecuteSqlTabStatements(app, workspace, settings, tab_id, tasks, std::move(notify), loc,
                          std::move(statements), requested_page, override_page_size, from_editor,
                          std::move(bound_params));
}

[[huxerui::composable]] View SqlParametersDialog(
    DialogContext dialog, std::vector<QueryParameterMeta> parameters,
    std::function<void(std::vector<PreparedParamValue>)> on_execute) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  auto values = UseState(std::vector<TextEditingValue>(parameters.size()));

  Views fields;
  fields.Reserve(parameters.size());
  for (std::size_t i = 0; i < parameters.size(); ++i) {
    const QueryParameterMeta& meta = parameters[i];
    TextEditingValue cur = i < values.Get().size() ? values.Get()[i] : TextEditingValue{};
    fields.Add(Column{
        Row{
            Text(meta.name)
                .Style(TextStyle{Font::System(font_size::kChip).WithWeight(FontWeight::SemiBold),
                                 spec.colors.on_surface}),
            Spacer(),
            MutedText(meta.type),
        }.With(CrossAlign{CrossAxisAlignment::Center}),
        TextField(std::move(cur))
            .Placeholder("NULL")
            .Variant(TextFieldVariant::Outlined)
            .LineLimits(TextFieldLineLimits::SingleLine())
            .OnChanged([values, i](const TextEditingValue& val) {
              values.Update([i, val](std::vector<TextEditingValue>& list) {
                if (i < list.size()) {
                  list[i] = val;
                }
              });
            }),
    }.With(Spacing{4.0F}, Padding{EdgeInsets::Symmetric(8.0F, 6.0F)}, CornerRadius{6.0F},
           Background{VisualFill{spec.colors.surface}}, Border{semantic.border_subtle, 1.0F})
     .Key("sql-param-" + std::to_string(i)));
  }

  return DialogCard(Column{
      Text(app::strings::sql_params_title, TextRole::Title),
      MutedText(UseString(app::strings::sql_params_subtitle)),
      ScrollView(Column{std::move(fields)}
                     .With(Spacing{6.0F}, CrossAlign{CrossAxisAlignment::Stretch}))
          .With(Frame{.max_height = 320.0F}),
      Row{
          Spacer(),
          ActionButton(Button(app::strings::action_cancel).OnClick([dialog] { dialog.Dismiss(); })),
          ActionButton(Button(app::strings::sql_params_run).OnClick([dialog, values, on_execute] {
                         const auto& raw = values.Get();
                         std::vector<PreparedParamValue> params;
                         params.reserve(raw.size());
                         for (const TextEditingValue& v : raw) {
                           const bool is_null = v.text.empty() || v.text == "NULL" || v.text == "null";
                           params.push_back(PreparedParamValue{
                               .text = is_null ? std::string{} : v.text,
                               .is_null = is_null,
                           });
                         }
                         dialog.Dismiss();
                         if (on_execute) {
                           on_execute(std::move(params));
                         }
                       }),
                       ButtonTone::Primary),
      }.With(Spacing{8.0F}, CrossAlign{CrossAxisAlignment::Center}),
  }.With(Spacing{10.0F}, CrossAlign{CrossAxisAlignment::Stretch})
                    .With(Frame{.width = 460.0F}));
}

[[huxerui::composable]] View SaveQueryDialog(
    DialogContext dialog, std::optional<SavedQuery> existing, std::string connection_key,
    std::string initial_database, std::string initial_name, std::string initial_sql,
    State<std::vector<SavedQuery>> saved_queries, std::string db_path, NotifyFn notify) {
  const auto config_db = UseService<ConfigDbService>();
  const LocalizedCatalog loc{UseService<Resources>(), UseService<SettingsModel>()};
  auto name_input = UseState(TextEditingValue::FromText(std::move(initial_name)));
  auto db_input = UseState(TextEditingValue::FromText(std::move(initial_database)));
  auto sql_input = UseState(TextEditingValue::FromText(std::move(initial_sql)));

  const auto save = [dialog, existing, connection_key, name_input, db_input, sql_input,
                     saved_queries, db_path, config_db, notify, loc] {
    const std::string name = TrimmedSql(name_input.Get().text);
    const std::string sql = TrimmedSql(sql_input.Get().text);
    if (name.empty() || sql.empty()) {
      if (notify) {
        notify(loc.Get(app::strings::toast_query_name_required));
      }
      return;
    }
    SavedQuery next{
        .id = existing ? existing->id : 0,
        .connection_key = connection_key,
        .database_name = TrimmedSql(db_input.Get().text),
        .name = name,
        .sql_text = sql,
    };
    std::vector<SavedQuery> list = saved_queries.Get();
    bool replaced = false;
    if (existing.has_value()) {
      if (auto it = std::ranges::find(list, *existing); it != list.end()) {
        *it = next;
        replaced = true;
      }
    }
    if (!replaced) {
      for (SavedQuery& item : list) {
        if (item.connection_key == next.connection_key &&
            item.database_name == next.database_name && item.name == next.name) {
          item = next;
          replaced = true;
          break;
        }
      }
    }
    if (!replaced) {
      list.push_back(next);
    }
    if (!PersistSavedQueryList(config_db, db_path, list)) {
      return;
    }
    saved_queries = std::move(list);
    dialog.Dismiss();
    if (notify) {
      notify(loc.Fmt(app::strings::toast_query_saved, name));
    }
  };

  return DialogCard(Column{
      Row{
          TintedIcon(app::images::query, UseTheme().colors.primary, 18.0F),
          Text(app::strings::save_query_dialog_title, TextRole::Title),
          Spacer(),
          ActionButton(Button(app::strings::action_cancel).OnClick([dialog] { dialog.Dismiss(); })),
          ActionButton(Button(app::strings::action_save).OnClick(save), ButtonTone::Primary),
      }.With(CrossAlign{CrossAxisAlignment::Center}, Spacing{8.0F}),
      TextField(name_input)
          .Label(app::strings::save_query_name_label)
          .Placeholder(app::strings::save_query_name_ph)
          .Variant(TextFieldVariant::Outlined)
          .LineLimits(TextFieldLineLimits::SingleLine())
          .OnChanged([name_input](const TextEditingValue& v) { name_input = v; }),
      TextField(db_input)
          .Label(app::strings::save_query_db_label)
          .Variant(TextFieldVariant::Outlined)
          .LineLimits(TextFieldLineLimits::SingleLine())
          .OnChanged([db_input](const TextEditingValue& v) { db_input = v; }),
      MonospaceField(
          TextField(sql_input)
              .Label(app::strings::save_query_sql_label)
              .Variant(TextFieldVariant::Outlined)
              .LineLimits(TextFieldLineLimits::MultiLine(5, 10))
              .OnChanged([sql_input](const TextEditingValue& v) { sql_input = v; })
              .With(Frame{.min_height = 120.0F})),
  }.With(Spacing{10.0F}, CrossAlign{CrossAxisAlignment::Stretch})
                    .With(Frame{.width = 540.0F}));
}

} // namespace dbpp
