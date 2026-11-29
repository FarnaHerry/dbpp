#include "ui/ui_common.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dbpp {

using namespace huxerui;
using namespace dbpp::ui;

[[huxerui::composable]] View TableDesignPage(
    State<AppModel> app, State<WorkspaceModel> workspace, std::uint64_t tab_id,
    TaskScope tasks, NotifyFn notify, AppThemeConfig theme_config, LanguageMode language_mode,
    bool system_dark) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  const LocalizedCatalog loc{UseService<Resources>(), UseService<SettingsModel>()};
  const auto dialogs = UseDialog();
  const auto menu = UseMenu();
  const auto clipboard = UseApplication().Clipboard();
  auto live_drafts = UseState(std::make_shared<std::unordered_map<std::string, std::string>>());
  const auto inline_editor_focused = UseState(std::make_shared<std::atomic<bool>>(false));

  const WorkspaceTab* tab = workspace.Get().FindTab(tab_id);
  if (tab == nullptr || tab->kind != WorkspaceTabKind::TableDesign) {
    return TableEmptyState(app::strings::table_tab_closed);
  }
  const DbSession* session = nullptr;
  for (const DbSession& open : app.Get().sessions) {
    if (open.id == tab->session_id) {
      session = &open;
      break;
    }
  }
  if (session == nullptr || !session->session || session->session->IsClosed()) {
    return TableEmptyState(app::strings::table_conn_disconnected);
  }

  const std::uint64_t session_id = session->id;
  const Dialect dialect = session->dialect;
  const bool read_only = session->read_only;
  const bool is_production = session->production_mode;
  const std::string prod_conn_name = session->name;

  Lifecycle(
      [app, workspace, tasks, tab_id, notify] {
        const WorkspaceTab* cur = workspace.Get().FindTab(tab_id);
        if (cur != nullptr && cur->kind == WorkspaceTabKind::TableDesign && !cur->design.loaded &&
            !cur->design.loading) {
          RequestLoadTableDesign(app, workspace, tasks, tab_id, notify);
        }
        return [] {};
      },
      tab_id);

  const TableDesignModel& design = tab->design;
  const DbObject& cur_obj = design.object;
  const bool editable = !read_only && !cur_obj.is_view;

  const auto copy_text = [clipboard, notify, loc](const std::string& text,
                                                  StringResource label_res) {
    if (clipboard && clipboard->SupportsSynchronousText() && clipboard->WriteText(text)) {
      if (notify) {
        notify(loc.Fmt(app::strings::toast_copied, loc.Get(label_res)));
      }
    } else if (notify) {
      notify(loc.Get(app::strings::toast_clipboard_unsupported));
    }
  };

  const auto flush_live_drafts = [app, workspace, tab_id, live_drafts]() {
    FlushLiveDesignEdits(app, workspace, tab_id, live_drafts.Get());
  };

  const auto reload_design = [app, workspace, tasks, tab_id, notify, loc] {
    const WorkspaceTab* cur = workspace.Get().FindTab(tab_id);
    if (cur == nullptr || cur->kind != WorkspaceTabKind::TableDesign) {
      return;
    }
    if (cur->design.HasPendingChanges()) {
      if (notify) {
        notify(loc.Get(app::strings::table_dirty_block));
      }
      return;
    }
    RequestLoadTableDesign(app, workspace, tasks, tab_id, notify);
  };

  const auto add_draft_column = [workspace, tab_id, flush_live_drafts, notify, loc] {
    flush_live_drafts();
    const WorkspaceTab* cur = workspace.Get().FindTab(tab_id);
    if (cur == nullptr || cur->kind != WorkspaceTabKind::TableDesign || cur->design.committing ||
        cur->is_view) {
      return;
    }
    const std::size_t existing_count = cur->design.object.columns.size();
    const auto created = AddDesignDraftColumn(workspace, tab_id);
    if (created.has_value() && existing_count > 10 && notify) {
      notify(loc.Get(app::strings::design_draft_added_hint));
    }
  };

  const auto remove_or_drop_selected_column = [workspace, tab_id, live_drafts, flush_live_drafts,
                                               notify, loc] {
    flush_live_drafts();
    const WorkspaceTab* cur = workspace.Get().FindTab(tab_id);
    if (cur == nullptr || cur->kind != WorkspaceTabKind::TableDesign ||
        !cur->design.selected_col_cell.has_value() || cur->design.committing || cur->is_view) {
      return;
    }
    const std::string row_id = cur->design.selected_col_cell->row_id;
    if (const auto draft_id = ParseDraftRowId(row_id)) {
      const std::string row_prefix = row_id + "\n";
      auto live = live_drafts.Get();
      for (auto it = live->begin(); it != live->end();) {
        if (it->first.starts_with(row_prefix)) {
          it = live->erase(it);
        } else {
          ++it;
        }
      }
      if (RemoveDesignDraftColumn(workspace, tab_id, *draft_id) && notify) {
        notify(loc.Get(app::strings::design_draft_removed_one));
      }
      return;
    }
    const std::size_t ridx = RowIndexFromId(row_id);
    if (ridx < cur->design.object.columns.size()) {
      (void)ToggleDesignColumnDrop(workspace, tab_id, ridx);
    }
  };

  const auto commit_design = [dialogs, app, workspace, tasks, tab_id, dialect, read_only,
                              is_production, prod_conn_name, theme_config, language_mode,
                              system_dark, flush_live_drafts, notify, loc] {
    flush_live_drafts();
    const WorkspaceTab* cur = workspace.Get().FindTab(tab_id);
    if (cur == nullptr || cur->kind != WorkspaceTabKind::TableDesign ||
        !cur->design.HasPendingChanges() || cur->design.committing || cur->is_view) {
      return;
    }
    const TableDesignSqlPlan plan = BuildTableDesignSqlPlan(
        dialect, cur->design.object, cur->design.pending_table_name,
        cur->design.pending_column_edits, cur->design.pending_column_drops,
        cur->design.pending_column_adds);
    if (!plan.Valid()) {
      const std::string err_msg = plan.errors.front();
      workspace.Update([tab_id, &err_msg](WorkspaceModel& ws) {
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
    const std::string summary = plan.PreviewSql();
    if (summary.empty()) {
      return;
    }
    RunGuardedWrite(
        WriteGuardContext{
            .read_only = read_only,
            .production_mode = is_production,
            .connection_name = prod_conn_name,
            .dialogs = dialogs,
            .notify = notify,
            .loc = loc,
            .theme_config = theme_config,
            .language_mode = language_mode,
            .system_dark = system_dark,
        },
        summary, [app, workspace, tasks, tab_id, notify] {
          RequestCommitTableDesign(app, workspace, tasks, tab_id, notify);
        });
  };

  const auto rollback_design = [workspace, tab_id, live_drafts, notify, loc] {
    live_drafts.Get()->clear();
    if (RollbackDesignChanges(workspace, tab_id) && notify) {
      notify(loc.Get(app::strings::table_draft_rolled_back));
    }
  };

  const std::vector<ColumnMeta>& cols = cur_obj.columns;
  const std::vector<IndexMeta>& indexes = cur_obj.indexes;
  const std::vector<ForeignKeyMeta>& fks = cur_obj.foreign_keys;
  const std::vector<TriggerMeta>& triggers = design.triggers;

  const TableDesignSqlPlan plan = BuildTableDesignSqlPlan(
      dialect, cur_obj, design.pending_table_name, design.pending_column_edits,
      design.pending_column_drops, design.pending_column_adds);
  const std::string preview_sql = plan.PreviewSql();

  const std::string header_name = cur_obj.name.empty() ? tab->design_display_label
                                                       : QualifiedName(dialect, cur_obj);
  const std::string target_db =
      cur_obj.db_schema.empty() ? ObjectDatabaseName(dialect, cur_obj) : cur_obj.db_schema;

  // Header toolbar (table name input stages rename locally; no immediate rename button)
  Views header_items;
  header_items.Add(TintedIcon(app::images::edit, semantic.accent_table, 17.0F));
  header_items.Add(Text(header_name)
                       .Style(TextStyle{Font::System(font_size::kTitle).WithWeight(FontWeight::SemiBold),
                                        spec.colors.on_surface})
                       .LineLimit(1)
                       .Overflow(TextOverflow::Ellipsis));
  if (design.HasPendingTableRename()) {
    const std::string pending_trimmed = TrimmedSql(*design.pending_table_name);
    if (!pending_trimmed.empty()) {
      header_items.Add(StatusBadge(UseString(app::strings::design_rename_badge, pending_trimmed),
                                   semantic.draft_accent, WithAlpha(semantic.draft_accent, 0.14F),
                                   WithAlpha(semantic.draft_accent, 0.40F)));
    }
  }
  if (is_production) {
    header_items.Add(StatusBadge(UseString(app::strings::badge_prod), spec.colors.error,
                                 WithAlpha(spec.colors.error, 0.14F),
                                 WithAlpha(spec.colors.error, 0.40F)));
  }
  if (read_only) {
    header_items.Add(StatusBadge(UseString(app::strings::badge_ro), spec.colors.on_surface_variant,
                                 spec.colors.surface_container, semantic.border_subtle));
  }
  header_items.Add(Spacer());
  if (editable) {
    header_items.Add(CompactTextField(
        TextField(design.table_name_input)
            .Placeholder(app::strings::edit_table_name_label)
            .Variant(TextFieldVariant::Outlined)
            .LineLimits(TextFieldLineLimits::SingleLine())
            .OnChanged([workspace, tab_id](const TextEditingValue& v) {
              StageDesignTableName(workspace, tab_id, v);
            }),
        28.0F, 8.0F)
                         .With(Frame{.width = 210.0F}, Enabled{!design.committing}));
  }
  header_items.Add(CompactActionButton(Button(app::strings::action_refresh).OnClick(reload_design),
                                       ButtonTone::Default, 28.0F, 10.0F)
                       .With(Enabled{!design.loading && !design.committing}));

  View header_bar = Row{std::move(header_items)}
                        .With(Padding{EdgeInsets::Symmetric(10.0F, 6.0F)}, Spacing{8.0F},
                              CrossAlign{CrossAxisAlignment::Center});

  // 5-Section horizontal switcher strip + top editing action toolbar on the right
  const int cur_sec = design.active_section;
  const auto set_section = [workspace, tab_id](int next_sec) {
    workspace.Update([tab_id, next_sec](WorkspaceModel& ws) {
      if (WorkspaceTab* target = ws.FindTab(tab_id);
          target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
        target->design.active_section = next_sec;
      }
    });
  };

  const std::size_t displayed_col_count = cols.size() + design.pending_column_adds.size();
  Views section_items;
  section_items.Add(SchemaSectionPill(loc.Get(app::strings::design_tab_ddl), cur_sec == 0,
                                      [set_section] { set_section(0); }, spec, semantic)
                        .Key("design-pill-ddl"));
  section_items.Add(
      SchemaSectionPill(
          loc.Fmt(app::strings::design_tab_columns, std::to_string(displayed_col_count)),
          cur_sec == 1, [set_section] { set_section(1); }, spec, semantic)
          .Key("design-pill-cols"));
  section_items.Add(
      SchemaSectionPill(loc.Fmt(app::strings::design_tab_indexes, std::to_string(indexes.size())),
                        cur_sec == 2, [set_section] { set_section(2); }, spec, semantic)
          .Key("design-pill-idx"));
  section_items.Add(
      SchemaSectionPill(loc.Fmt(app::strings::design_tab_fks, std::to_string(fks.size())),
                        cur_sec == 3, [set_section] { set_section(3); }, spec, semantic)
          .Key("design-pill-fk"));
  section_items.Add(
      SchemaSectionPill(
          loc.Fmt(app::strings::design_tab_triggers, std::to_string(triggers.size())),
          cur_sec == 4, [set_section] { set_section(4); }, spec, semantic)
          .Key("design-pill-trg"));
  section_items.Add(Spacer());

  if (editable) {
    if (cur_sec == 1) {
      section_items.Add(CompactActionButton(Button(app::strings::design_add_col)
                                                .OnClick(add_draft_column),
                                            ButtonTone::Default, 28.0F, 10.0F)
                            .With(Enabled{!design.committing})
                            .Key("design-top-add-col"));
    }
    if (design.HasPendingChanges()) {
      const std::string commit_label =
          design.committing
              ? UseString(app::strings::table_committing)
              : UseString(app::strings::table_commit_n, design.PendingChangeCount());
      section_items.Add(CompactActionButton(Button(commit_label).OnClick(commit_design),
                                            ButtonTone::Primary, 28.0F, 10.0F)
                            .With(Enabled{!design.committing})
                            .Key("design-top-commit"));
      section_items.Add(CompactActionButton(Button(app::strings::table_rollback)
                                                .OnClick(rollback_design),
                                            ButtonTone::Default, 28.0F, 10.0F)
                            .With(Enabled{!design.committing})
                            .Key("design-top-rollback"));
    }
    if (cur_sec == 1) {
      bool sel_is_draft = false;
      bool sel_is_pending_drop = false;
      if (design.selected_col_cell.has_value()) {
        const std::string& rid = design.selected_col_cell->row_id;
        sel_is_draft = IsDraftRowId(rid);
        if (!sel_is_draft) {
          const std::size_t ridx = RowIndexFromId(rid);
          if (ridx < cols.size()) {
            sel_is_pending_drop = design.IsColumnPendingDrop(ridx);
          }
        }
      }
      const StringResource del_res =
          sel_is_draft
              ? app::strings::design_remove_draft_col
              : (sel_is_pending_drop ? app::strings::design_undo_drop_col
                                     : app::strings::design_drop_col);
      section_items.Add(
          CompactActionButton(Button(del_res).OnClick(remove_or_drop_selected_column),
                              (sel_is_pending_drop || sel_is_draft) ? ButtonTone::Default
                                                                    : ButtonTone::Danger,
                              28.0F, 10.0F)
              .With(Enabled{!design.committing && design.selected_col_cell.has_value()})
              .Key("design-top-drop-col"));
    }
  }

  View section_bar = Row{std::move(section_items)}
                         .With(Padding{EdgeInsets::Symmetric(10.0F, 4.0F)}, Spacing{6.0F},
                               CrossAlign{CrossAxisAlignment::Center});

  const std::unordered_map<std::string, float>& widths = design.column_widths;
  const auto on_col_resized = [workspace, tab_id](const DataTableColumnResize& r) {
    workspace.Update([tab_id, &r](WorkspaceModel& ws) {
      if (WorkspaceTab* target = ws.FindTab(tab_id);
          target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
        target->design.column_widths[r.column_id] = r.width;
      }
    });
  };

  View section_body;
  if (cur_sec == 0) {
    const std::string ddl = design.ddl;
    View ddl_actions = Row{
        CompactActionButton(
            Button(app::strings::design_copy_ddl).OnClick([copy_text, ddl] {
              copy_text(ddl, app::strings::design_ddl_copied_label);
            }),
            ButtonTone::Default, 28.0F, 10.0F)
            .With(Enabled{!ddl.empty()}),
        CompactActionButton(
            Button(app::strings::design_open_in_sql).OnClick(
                [app, workspace, session_id, ddl, header_name, target_db] {
                  (void)OpenSqlTab(app, workspace, session_id, ddl, "DDL · " + header_name,
                                   target_db);
                }),
            ButtonTone::Primary, 28.0F, 10.0F)
            .With(Enabled{!ddl.empty()}),
        Spacer(),
    }.With(Spacing{8.0F}, CrossAlign{CrossAxisAlignment::Center});

    View ddl_card =
        ddl.empty()
            ? TableEmptyState(app::strings::design_ddl_empty).With(Grow(1.0F))
            : ScrollView(
                  Text(ddl)
                      .Style(TextStyle{Font::Monospace(13.0F), spec.colors.on_surface})
                      .With(Padding{EdgeInsets::Symmetric(14.0F, 12.0F)}))
                  .With(Grow(1.0F), CornerRadius{6.0F}, Background{VisualFill{spec.colors.surface}},
                        Border{semantic.border_subtle, 1.0F});

    section_body = Column{std::move(ddl_actions), std::move(ddl_card)}
                       .With(Grow(1.0F), Padding{EdgeInsets::Symmetric(10.0F, 8.0F)},
                             Spacing{8.0F}, CrossAlign{CrossAxisAlignment::Stretch});
  } else if (cur_sec == 1) {
    // Columns (Fields) inline-editable DataTable + SQL preview card below
    View table_area;
    if (cols.empty() && design.pending_column_adds.empty()) {
      table_area = TableEmptyState(app::strings::schema_dialog_empty).With(Grow(1.0F));
    } else if (!editable) {
      const auto col_ctx = [menu, loc, copy_text, cols](Point pos, std::size_t ridx, std::size_t) {
        if (ridx >= cols.size()) {
          return;
        }
        const ColumnMeta& cm = cols[ridx];
        std::vector<MenuEntry> entries;
        entries.emplace_back(MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_name),
                                      [copy_text, name = cm.name] {
                                        copy_text(name, app::strings::sidebar_copy_col_label);
                                      }));
        entries.emplace_back(MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_type),
                                      [copy_text, tp = cm.type] {
                                        copy_text(tp.empty() ? "ANY" : tp,
                                                  app::strings::design_ctx_copy_type);
                                      }));
        menu.ShowAt(pos, std::move(entries));
      };

      DataTableOptions opts{
          .rows = MakeSequentialRows(cols.size()),
          .columns = BuildSchemaColumnsTable(cols, widths, spec, semantic, loc, col_ctx),
          .row_height = 28.0F,
          .header_height = 30.0F,
          .frozen_column_count = 0,
          .sort = std::nullopt,
          .selected_cell = design.selected_col_cell,
      };
      table_area =
          DataTable(std::move(opts))
              .On<DataTableEvents::SelectionRequested>(
                  [workspace, tab_id](const DataTableCellId& cell) {
                    workspace.Update([tab_id, cell](WorkspaceModel& ws) {
                      if (WorkspaceTab* target = ws.FindTab(tab_id);
                          target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
                        target->design.selected_col_cell = cell;
                      }
                    });
                  })
              .On<DataTableEvents::ColumnResized>(on_col_resized)
              .With(Grow(1.0F), CornerRadius{6.0F}, Border{semantic.border_subtle, 1.0F})
              .Key("design-cols-ro-" + std::to_string(tab_id) + "-" +
                   std::to_string(design.snapshot_version));
    } else {
      const auto col_ctx = [menu, loc, copy_text, app, workspace, tab_id, dialect, live_drafts,
                            flush_live_drafts, notify,
                            danger = semantic.status_failed](Point pos, std::string row_id) {
        const WorkspaceTab* cur = workspace.Get().FindTab(tab_id);
        if (cur == nullptr || cur->kind != WorkspaceTabKind::TableDesign) {
          return;
        }
        const TableDesignModel& cur_design = cur->design;
        std::vector<MenuEntry> entries;

        if (const auto draft_id = ParseDraftRowId(row_id)) {
          const PendingAddColumn* found = nullptr;
          for (const PendingAddColumn& add : cur_design.pending_column_adds) {
            if (add.draft_id == *draft_id) {
              found = &add;
              break;
            }
          }
          if (found == nullptr) {
            return;
          }
          if (!found->name.empty()) {
            entries.emplace_back(
                MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_name),
                         [copy_text, name = found->name] {
                           copy_text(name, app::strings::sidebar_copy_col_label);
                         }));
          }
          if (!found->type.empty()) {
            entries.emplace_back(
                MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_type),
                         [copy_text, tp = found->type] {
                           copy_text(tp, app::strings::design_ctx_copy_type);
                         }));
          }
          entries.emplace_back(
              MenuItem(app::images::edit, loc.Get(app::strings::design_ctx_toggle_nullable),
                       [app, workspace, tab_id, row_id, flush_live_drafts] {
                         flush_live_drafts();
                         (void)ToggleDesignColumnNullable(app, workspace, tab_id, row_id);
                       }));
          entries.emplace_back(MenuSection{});
          entries.emplace_back(
              MenuItem(app::images::trash, loc.Get(app::strings::design_remove_draft_col),
                       [workspace, tab_id, live_drafts, flush_live_drafts, row_id,
                        draft_val = *draft_id, notify, loc] {
                         flush_live_drafts();
                         const std::string row_prefix = row_id + "\n";
                         auto live = live_drafts.Get();
                         for (auto it = live->begin(); it != live->end();) {
                           if (it->first.starts_with(row_prefix)) {
                             it = live->erase(it);
                           } else {
                             ++it;
                           }
                         }
                         if (RemoveDesignDraftColumn(workspace, tab_id, draft_val) && notify) {
                           notify(loc.Get(app::strings::design_draft_removed_one));
                         }
                       })
                  .IconTint(danger)
                  .Enabled(!cur_design.committing));
          menu.ShowAt(pos, std::move(entries));
          return;
        }

        const std::size_t ridx = RowIndexFromId(row_id);
        if (ridx >= cur_design.object.columns.size()) {
          return;
        }
        const ColumnMeta& cm = cur_design.object.columns[ridx];
        const PendingColumnEdit* edit = cur_design.FindColumnEdit(ridx);
        const std::string eff_name = (edit != nullptr && edit->name.has_value()) ? *edit->name : cm.name;
        const std::string eff_type = (edit != nullptr && edit->type.has_value())
                                         ? *edit->type
                                         : (cm.type.empty() ? std::string{"ANY"} : cm.type);
        const bool dropped = cur_design.IsColumnPendingDrop(ridx);

        workspace.Update([tab_id, row_id](WorkspaceModel& ws) {
          if (WorkspaceTab* target = ws.FindTab(tab_id);
              target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
            target->design.selected_col_cell =
                DataTableCellId{.row_id = row_id, .column_id = "col_name"};
          }
        });

        entries.emplace_back(MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_name),
                                      [copy_text, eff_name] {
                                        copy_text(eff_name, app::strings::sidebar_copy_col_label);
                                      }));
        entries.emplace_back(MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_type),
                                      [copy_text, eff_type] {
                                        copy_text(eff_type, app::strings::design_ctx_copy_type);
                                      }));
        if (!dropped && dialect != Dialect::Sqlite) {
          entries.emplace_back(
              MenuItem(app::images::edit, loc.Get(app::strings::design_ctx_toggle_nullable),
                       [app, workspace, tab_id, row_id, flush_live_drafts] {
                         flush_live_drafts();
                         (void)ToggleDesignColumnNullable(app, workspace, tab_id, row_id);
                       })
                  .Enabled(!cur_design.committing));
        }
        entries.emplace_back(MenuSection{});
        MenuItem drop_item(
            app::images::trash,
            loc.Get(dropped ? app::strings::design_undo_drop_col : app::strings::design_drop_col),
            [workspace, tab_id, ridx, flush_live_drafts] {
              flush_live_drafts();
              (void)ToggleDesignColumnDrop(workspace, tab_id, ridx);
            });
        if (!dropped) {
          drop_item = std::move(drop_item).IconTint(danger);
        }
        entries.emplace_back(std::move(drop_item).Enabled(!cur_design.committing));
        menu.ShowAt(pos, std::move(entries));
      };

      EditableDesignColumnsCallbacks col_cbs{
          .on_context_menu = col_ctx,
          .on_toggle_nullable =
              [app, workspace, tab_id, flush_live_drafts](std::string row_id) {
                flush_live_drafts();
                (void)ToggleDesignColumnNullable(app, workspace, tab_id, row_id);
              },
          .on_readonly_hint =
              [notify](std::string msg) {
                if (notify) {
                  notify(std::move(msg));
                }
              },
      };

      DataTableOptions opts{
          .rows = MakeDesignColumnRows(cols.size(), design.pending_column_adds),
          .columns = BuildEditableDesignColumnsTable(
              dialect, design, !design.committing, spec, semantic, loc, live_drafts.Get(),
              inline_editor_focused.Get(), std::move(col_cbs)),
          .row_height = 28.0F,
          .header_height = 30.0F,
          .frozen_column_count = 0,
          .sort = std::nullopt,
          .selected_cell = design.selected_col_cell,
      };
      table_area =
          DataTable(std::move(opts))
              .On<DataTableEvents::SelectionRequested>(
                  [workspace, tab_id](const DataTableCellId& cell) {
                    workspace.Update([tab_id, cell](WorkspaceModel& ws) {
                      if (WorkspaceTab* target = ws.FindTab(tab_id);
                          target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
                        target->design.selected_col_cell = cell;
                      }
                    });
                  })
              .On<DataTableEvents::EditSubmitted>(
                  [app, workspace, tab_id, live_drafts](const DataTableEditRequest& edit) {
                    live_drafts.Get()->erase(
                        DraftCellBufferKey(edit.cell_id.row_id, edit.cell_id.column_id));
                    StageDesignColumnCellEdit(app, workspace, tab_id, edit.cell_id.row_id,
                                              edit.cell_id.column_id, edit.text);
                  })
              .On<DataTableEvents::ColumnResized>(on_col_resized)
              .With(Grow(1.0F), CornerRadius{6.0F}, Border{semantic.border_subtle, 1.0F})
              .Key("design-cols-table-" + std::to_string(tab_id) + "-" +
                   std::to_string(design.snapshot_version));
    }

    Views col_items;
    col_items.Add(std::move(table_area).With(Grow(1.0F)).Key("design-cols-grid"));

    if (editable) {
      std::string display_preview = preview_sql;
      if (!plan.errors.empty()) {
        std::string err_lines;
        for (std::size_t i = 0; i < plan.errors.size(); ++i) {
          if (i > 0) err_lines.push_back('\n');
          err_lines += "-- ⚠ " + plan.errors[i];
        }
        if (display_preview.empty()) {
          display_preview = std::move(err_lines);
        } else {
          display_preview += "\n\n" + err_lines;
        }
      }
      const bool has_preview_sql = !preview_sql.empty();

      Views preview_header;
      preview_header.Add(Caption(UseString(app::strings::design_pending_sql_preview)));
      if (!plan.statements.empty()) {
        preview_header.Add(
            StatusBadge(UseString(app::strings::design_sql_stmt_count, plan.statements.size()),
                        spec.colors.on_primary_container, spec.colors.primary_container,
                        WithAlpha(spec.colors.primary, 0.35F)));
      }
      if (!plan.errors.empty()) {
        preview_header.Add(
            Text(plan.errors.front())
                .Style(TextStyle{Font::System(font_size::kChip), semantic.warning})
                .LineLimit(1)
                .Overflow(TextOverflow::Ellipsis)
                .With(Grow(1.0F)));
      } else {
        preview_header.Add(Spacer());
      }
      preview_header.Add(
          CompactActionButton(
              Button(app::strings::design_copy_sql).OnClick([copy_text, preview_sql] {
                copy_text(preview_sql, app::strings::design_sql_copied_label);
              }),
              ButtonTone::Default, 24.0F, 8.0F)
              .With(Enabled{has_preview_sql}));
      preview_header.Add(
          CompactActionButton(
              Button(app::strings::design_open_in_sql)
                  .OnClick([app, workspace, session_id, preview_sql, header_name, target_db] {
                    (void)OpenSqlTab(app, workspace, session_id, preview_sql,
                                     "ALTER · " + header_name, target_db);
                  }),
              ButtonTone::Default, 24.0F, 8.0F)
              .With(Enabled{has_preview_sql}));

      View preview_box =
          ScrollView(
              Text(display_preview.empty() ? loc.Get(app::strings::design_sql_preview_empty)
                                           : display_preview)
                  .Style(TextStyle{Font::Monospace(12.0F),
                                   display_preview.empty() ? spec.colors.on_surface_variant
                                                           : spec.colors.on_surface})
                  .With(Padding{EdgeInsets::Symmetric(10.0F, 8.0F)}))
              .With(Frame{.min_height = 72.0F, .max_height = 160.0F}, CornerRadius{5.0F},
                    Background{VisualFill{spec.colors.surface_container}});

      View preview_card =
          Column{
              Row{std::move(preview_header)}
                  .With(Spacing{8.0F}, CrossAlign{CrossAxisAlignment::Center}),
              std::move(preview_box),
          }
              .With(Padding{EdgeInsets::Symmetric(10.0F, 8.0F)}, Spacing{6.0F},
                    CrossAlign{CrossAxisAlignment::Stretch}, CornerRadius{6.0F},
                    Background{VisualFill{spec.colors.surface}},
                    Border{semantic.border_subtle, 1.0F});

      col_items.Add(std::move(preview_card).Key("design-cols-sql-preview"));
    }

    section_body = Column{std::move(col_items)}
                       .With(Grow(1.0F), Padding{EdgeInsets::Symmetric(10.0F, 8.0F)},
                             Spacing{8.0F}, CrossAlign{CrossAxisAlignment::Stretch});
  } else if (cur_sec == 2) {
    if (indexes.empty()) {
      section_body = TableEmptyState(app::strings::design_indexes_empty).With(Grow(1.0F));
    } else {
      const auto idx_ctx = [menu, loc, copy_text, app, workspace, session_id, indexes, target_db](
                               Point pos, std::size_t ridx, std::size_t) {
        if (ridx >= indexes.size()) {
          return;
        }
        const IndexMeta& ix = indexes[ridx];
        std::vector<MenuEntry> entries;
        entries.emplace_back(MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_name),
                                      [copy_text, name = ix.name] {
                                        copy_text(name, app::strings::design_ctx_copy_name);
                                      }));
        if (!ix.definition.empty()) {
          entries.emplace_back(
              MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_def),
                       [copy_text, def = ix.definition] {
                         copy_text(def, app::strings::design_def_copied_label);
                       }));
          entries.emplace_back(
              MenuItem(app::images::sql_console, loc.Get(app::strings::design_ctx_open_sql),
                       [app, workspace, session_id, ix, target_db] {
                         (void)OpenSqlTab(app, workspace, session_id, ix.definition,
                                          "Index · " + ix.name, target_db);
                       }));
        }
        menu.ShowAt(pos, std::move(entries));
      };
      DataTableOptions opts{
          .rows = MakeSequentialRows(indexes.size()),
          .columns = BuildSchemaIndexesTable(indexes, widths, spec, loc, idx_ctx),
          .row_height = 28.0F,
          .header_height = 30.0F,
          .frozen_column_count = 0,
          .sort = std::nullopt,
          .selected_cell = std::nullopt,
      };
      section_body =
          Column{
              DataTable(std::move(opts))
                  .On<DataTableEvents::ColumnResized>(on_col_resized)
                  .With(Grow(1.0F), CornerRadius{6.0F}, Border{semantic.border_subtle, 1.0F})
                  .Key("design-idx-table-" + std::to_string(tab_id)),
          }
              .With(Grow(1.0F), Padding{EdgeInsets::Symmetric(10.0F, 8.0F)},
                    CrossAlign{CrossAxisAlignment::Stretch});
    }
  } else if (cur_sec == 3) {
    if (fks.empty()) {
      section_body = TableEmptyState(app::strings::design_fks_empty).With(Grow(1.0F));
    } else {
      const auto fk_ctx = [menu, loc, copy_text, fks](Point pos, std::size_t ridx) {
        if (ridx >= fks.size()) {
          return;
        }
        const ForeignKeyMeta& fk = fks[ridx];
        std::vector<MenuEntry> entries;
        if (!fk.constraint_name.empty()) {
          entries.emplace_back(
              MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_name),
                       [copy_text, name = fk.constraint_name] {
                         copy_text(name, app::strings::design_ctx_copy_name);
                       }));
        }
        if (!fk.fk_table.empty()) {
          entries.emplace_back(
              MenuItem(app::images::copy, loc.Get(app::strings::sidebar_ctx_copy_name),
                       [copy_text, tbl = fk.fk_table] {
                         copy_text(tbl, app::strings::sidebar_copy_name_label);
                       }));
        }
        if (!entries.empty()) {
          menu.ShowAt(pos, std::move(entries));
        }
      };
      DataTableOptions opts{
          .rows = MakeSequentialRows(fks.size()),
          .columns = BuildSchemaForeignKeysTable(fks, widths, spec, semantic, loc, fk_ctx),
          .row_height = 28.0F,
          .header_height = 30.0F,
          .frozen_column_count = 0,
          .sort = std::nullopt,
          .selected_cell = std::nullopt,
      };
      section_body =
          Column{
              DataTable(std::move(opts))
                  .On<DataTableEvents::ColumnResized>(on_col_resized)
                  .With(Grow(1.0F), CornerRadius{6.0F}, Border{semantic.border_subtle, 1.0F})
                  .Key("design-fk-table-" + std::to_string(tab_id)),
          }
              .With(Grow(1.0F), Padding{EdgeInsets::Symmetric(10.0F, 8.0F)},
                    CrossAlign{CrossAxisAlignment::Stretch});
    }
  } else {
    if (triggers.empty()) {
      section_body = TableEmptyState(app::strings::design_triggers_empty).With(Grow(1.0F));
    } else {
      const auto trg_ctx = [menu, loc, copy_text, app, workspace, session_id, triggers, target_db](
                               Point pos, std::size_t ridx, std::size_t) {
        if (ridx >= triggers.size()) {
          return;
        }
        const TriggerMeta& trg = triggers[ridx];
        std::vector<MenuEntry> entries;
        entries.emplace_back(MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_name),
                                      [copy_text, name = trg.name] {
                                        copy_text(name, app::strings::design_ctx_copy_name);
                                      }));
        if (!trg.definition.empty()) {
          entries.emplace_back(
              MenuItem(app::images::copy, loc.Get(app::strings::design_ctx_copy_def),
                       [copy_text, def = trg.definition] {
                         copy_text(def, app::strings::design_def_copied_label);
                       }));
          entries.emplace_back(
              MenuItem(app::images::sql_console, loc.Get(app::strings::design_ctx_open_sql),
                       [app, workspace, session_id, trg, target_db] {
                         (void)OpenSqlTab(app, workspace, session_id, trg.definition,
                                          "Trigger · " + trg.name, target_db);
                       }));
        }
        menu.ShowAt(pos, std::move(entries));
      };
      DataTableOptions opts{
          .rows = MakeSequentialRows(triggers.size()),
          .columns = BuildSchemaTriggersTable(triggers, widths, spec, loc, trg_ctx),
          .row_height = 28.0F,
          .header_height = 30.0F,
          .frozen_column_count = 0,
          .sort = std::nullopt,
          .selected_cell = design.selected_trigger_cell,
      };
      Views trg_views;
      trg_views.Add(
          DataTable(std::move(opts))
              .On<DataTableEvents::SelectionRequested>(
                  [triggers, workspace, tab_id](const DataTableCellId& cell) {
                    const std::size_t ridx = RowIndexFromId(cell.row_id);
                    workspace.Update([tab_id, cell, ridx, max_trg = triggers.size()](WorkspaceModel& ws) {
                      if (WorkspaceTab* target = ws.FindTab(tab_id);
                          target != nullptr && target->kind == WorkspaceTabKind::TableDesign) {
                        target->design.selected_trigger_cell = cell;
                        if (ridx != static_cast<std::size_t>(-1) && ridx < max_trg) {
                          target->design.selected_trigger_idx = static_cast<int>(ridx);
                        }
                      }
                    });
                  })
              .On<DataTableEvents::ColumnResized>(on_col_resized)
              .With(Grow(1.0F), CornerRadius{6.0F}, Border{semantic.border_subtle, 1.0F})
              .Key("design-trg-table-" + std::to_string(tab_id)));

      const int sel_trg = design.selected_trigger_idx;
      if (sel_trg >= 0 && static_cast<std::size_t>(sel_trg) < triggers.size()) {
        const TriggerMeta& trg = triggers[static_cast<std::size_t>(sel_trg)];
        if (!trg.definition.empty()) {
          trg_views.Add(
              Column{
                  Row{
                      Caption(UseString(app::strings::design_trigger_def_label) + " · " + trg.name),
                      Spacer(),
                      CompactActionButton(
                          Button(app::strings::design_copy_def).OnClick([copy_text,
                                                                         def = trg.definition] {
                            copy_text(def, app::strings::design_def_copied_label);
                          }),
                          ButtonTone::Default, 26.0F, 8.0F),
                      CompactActionButton(
                          Button(app::strings::design_open_in_sql)
                              .OnClick([app, workspace, session_id, trg, target_db] {
                                (void)OpenSqlTab(app, workspace, session_id, trg.definition,
                                                 "Trigger · " + trg.name, target_db);
                              }),
                          ButtonTone::Primary, 26.0F, 8.0F),
                  }.With(Spacing{6.0F}, CrossAlign{CrossAxisAlignment::Center}),
                  ScrollView(
                      Text(trg.definition)
                          .Style(TextStyle{Font::Monospace(12.0F), spec.colors.on_surface})
                          .With(Padding{EdgeInsets::Symmetric(10.0F, 8.0F)}))
                      .With(Frame{.max_height = 140.0F}, CornerRadius{5.0F},
                            Background{VisualFill{spec.colors.surface_container}}),
              }
                  .With(Padding{EdgeInsets::Symmetric(10.0F, 8.0F)}, Spacing{6.0F},
                        CrossAlign{CrossAxisAlignment::Stretch}, CornerRadius{6.0F},
                        Background{VisualFill{spec.colors.surface}},
                        Border{semantic.border_subtle, 1.0F})
                  .Key("design-trg-detail-" + std::to_string(tab_id)));
        }
      }
      section_body = Column{std::move(trg_views)}
                         .With(Grow(1.0F), Padding{EdgeInsets::Symmetric(10.0F, 8.0F)},
                               Spacing{8.0F}, CrossAlign{CrossAxisAlignment::Stretch});
    }
  }

  Views page_items;
  page_items.Add(std::move(header_bar).Key("design-header-" + std::to_string(tab_id)));
  page_items.Add(std::move(section_bar).Key("design-sections-" + std::to_string(tab_id)));
  page_items.Add(Divider().Key("design-div-" + std::to_string(tab_id)));
  if (!design.error.empty()) {
    page_items.Add(ErrorText(design.error)
                       .With(Padding{EdgeInsets::Symmetric(10.0F, 4.0F)})
                       .Key("design-err-" + std::to_string(tab_id)));
  }
  const bool is_busy_now = design.loading || design.committing;
  const StringVariant busy_label =
      design.committing ? StringVariant(app::strings::table_committing)
                        : StringVariant(app::strings::schema_dialog_loading);
  page_items.Add(LoadingOverlay(std::move(section_body), is_busy_now, busy_label)
                     .With(Grow(1.0F))
                     .Key("design-body-" + std::to_string(tab_id)));

  return Column{std::move(page_items)}.With(Grow(1.0F), Spacing{0.0F},
                                            CrossAlign{CrossAxisAlignment::Stretch});
}

} // namespace dbpp
