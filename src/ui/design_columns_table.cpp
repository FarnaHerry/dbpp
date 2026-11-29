#include "ui/ui_common.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <functional>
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

namespace {

float ResolvedDesignColumnWidth(const std::unordered_map<std::string, float>& widths,
                                const std::string& id, float fallback, float min_w, float max_w) {
  if (const auto it = widths.find(id); it != widths.end()) {
    return std::clamp(it->second, min_w, max_w);
  }
  return std::clamp(fallback, min_w, max_w);
}

[[huxerui::composable]] View ReadOnlyCellEditorGuard(std::string text,
                                                      std::function<void()> on_cancel,
                                                      std::function<void()> on_hint) {
  const ThemeSpec& spec = UseTheme();
  Lifecycle([on_cancel = std::move(on_cancel), on_hint = std::move(on_hint)] {
    if (on_hint) {
      on_hint();
    }
    if (on_cancel) {
      on_cancel();
    }
    return [] {};
  });
  return Row{
      Text(std::move(text))
          .Style(TextStyle{Font::Monospace(font_size::kChip), spec.colors.on_surface_variant})
          .LineLimit(1)
          .Overflow(TextOverflow::Ellipsis),
  }
      .With(Frame{.min_height = 26.0F}, CrossAlign{CrossAxisAlignment::Center},
            Padding{EdgeInsets::Symmetric(6.0F, 0.0F)});
}

const PendingAddColumn* FindDraftAddColumn(const std::vector<PendingAddColumn>& adds,
                                           std::uint64_t draft_id) noexcept {
  for (const PendingAddColumn& add : adds) {
    if (add.draft_id == draft_id) {
      return &add;
    }
  }
  return nullptr;
}

std::string DesignCellEditorInitialText(
    const TableDesignModel& design,
    const std::shared_ptr<std::unordered_map<std::string, std::string>>& live_drafts,
    const std::string& row_id, const std::string& col_id) {
  if (live_drafts) {
    if (const auto it = live_drafts->find(DraftCellBufferKey(row_id, col_id));
        it != live_drafts->end()) {
      return it->second;
    }
  }
  if (const auto draft_id = ParseDraftRowId(row_id)) {
    const PendingAddColumn* add = FindDraftAddColumn(design.pending_column_adds, *draft_id);
    if (add == nullptr) {
      return {};
    }
    if (col_id == "col_name") return add->name;
    if (col_id == "col_type") return add->type;
    if (col_id == "col_default") return add->default_expr;
    return {};
  }
  const std::size_t ridx = RowIndexFromId(row_id);
  if (ridx >= design.object.columns.size()) {
    return {};
  }
  const ColumnMeta& orig = design.object.columns[ridx];
  const PendingColumnEdit* edit = design.FindColumnEdit(ridx);
  if (col_id == "col_name") {
    return (edit != nullptr && edit->name.has_value()) ? *edit->name : orig.name;
  }
  if (col_id == "col_type") {
    if (edit != nullptr && edit->type.has_value()) {
      return *edit->type;
    }
    return orig.type.empty() ? std::string{"ANY"} : orig.type;
  }
  if (col_id == "col_default") {
    return (edit != nullptr && edit->default_expr.has_value()) ? *edit->default_expr
                                                               : orig.default_expr;
  }
  return {};
}

} // namespace

DataTableRowSource MakeDesignColumnRows(std::size_t existing_count,
                                        const std::vector<PendingAddColumn>& adds) {
  const std::size_t total = existing_count + adds.size();
  return DataTableRowSource{
      .count = total,
      .id_at = [existing_count, adds](std::size_t index) -> std::string {
        if (index < existing_count) {
          return std::to_string(index);
        }
        const std::size_t add_idx = index - existing_count;
        if (add_idx < adds.size()) {
          return "draft:" + std::to_string(adds[add_idx].draft_id);
        }
        return std::to_string(index);
      },
      .index_of = [existing_count, adds](std::string_view id) -> std::optional<std::size_t> {
        if (const auto draft_id = ParseDraftRowId(id)) {
          for (std::size_t i = 0; i < adds.size(); ++i) {
            if (adds[i].draft_id == *draft_id) {
              return existing_count + i;
            }
          }
          return std::nullopt;
        }
        const std::size_t index = RowIndexFromId(id);
        if (index == static_cast<std::size_t>(-1) || index >= existing_count) {
          return std::nullopt;
        }
        return index;
      },
  };
}

void FlushLiveDesignEdits(const State<AppModel>& app, const State<WorkspaceModel>& workspace,
                          std::uint64_t tab_id,
                          const std::shared_ptr<std::unordered_map<std::string, std::string>>& live) {
  if (!live || live->empty()) {
    return;
  }
  auto pending = std::move(*live);
  live->clear();
  for (const auto& [key, val] : pending) {
    const std::size_t sep = key.find('\n');
    if (sep == std::string::npos) {
      continue;
    }
    const std::string_view row_id(key.data(), sep);
    const std::string_view col_id(key.data() + sep + 1, key.size() - sep - 1);
    StageDesignColumnCellEdit(app, workspace, tab_id, row_id, col_id, val);
  }
}

std::vector<DataTableColumn> BuildEditableDesignColumnsTable(
    Dialect dialect, const TableDesignModel& design, bool editable, const ThemeSpec& spec,
    const SemanticColors& semantic, const LocalizedCatalog& loc,
    std::shared_ptr<std::unordered_map<std::string, std::string>> live_drafts,
    std::shared_ptr<std::atomic<bool>> inline_editor_focused,
    EditableDesignColumnsCallbacks callbacks) {
  auto design_ptr = std::make_shared<TableDesignModel>(design);
  std::vector<DataTableColumn> out;
  out.reserve(7);
  out.push_back(MakeRowNumberColumn(0, design.object.columns.size(), design.column_widths,
                                    spec.colors.on_surface_variant, semantic.draft_accent,
                                    design.pending_column_drops, semantic.danger));

  const TextStyle name_style{Font::System(font_size::kChip).WithWeight(FontWeight::SemiBold),
                             spec.colors.on_surface};
  const TextStyle mono_style{Font::Monospace(font_size::kChip), spec.colors.on_surface};
  const TextStyle muted_style{Font::System(font_size::kChip), spec.colors.on_surface_variant};
  const TextStyle pk_style{Font::Monospace(font_size::kChip).WithWeight(FontWeight::SemiBold),
                           spec.colors.primary};
  const TextStyle draft_empty_style{
      Font::Monospace(font_size::kChip).WithSlant(FontSlant::Italic),
      WithAlpha(semantic.draft_accent, 0.72F)};
  const TextStyle draft_filled_style{
      Font::Monospace(font_size::kChip).WithWeight(FontWeight::SemiBold), semantic.draft_accent};
  const TextStyle edited_style{
      Font::Monospace(font_size::kChip).WithWeight(FontWeight::SemiBold), semantic.draft_accent};
  const TextStyle del_style{
      .font = Font::Monospace(font_size::kChip).WithWeight(FontWeight::SemiBold),
      .foreground = semantic.danger,
      .decoration = TextDecoration::StrikeThrough,
  };

  const std::string draft_first_empty = loc.Get(app::strings::table_draft_first_col_empty);
  const std::string draft_other_empty = loc.Get(app::strings::table_draft_other_col_empty);
  const std::string draft_acc_empty = loc.Get(app::strings::table_draft_accessibility_empty);
  const std::string pending_del_tip = loc.Get(app::strings::table_pending_delete_tooltip);
  const std::string sqlite_note = loc.Get(app::strings::design_sqlite_alter_note);
  const std::string yes_label = loc.Get(app::strings::schema_val_yes);
  const std::string not_null_label = loc.Get(app::strings::schema_val_not_null);
  const std::string pk_label = loc.Get(app::strings::edit_table_col_pk);

  auto wrap_cell = [on_ctx = callbacks.on_context_menu](View content, Color bg,
                                                      std::string row_id) -> View {
    View box = Row{std::move(content)}
                   .With(Frame{.min_height = 26.0F}, CrossAlign{CrossAxisAlignment::Center},
                         Background{VisualFill{bg}});
    if (on_ctx) {
      box = std::move(box).On<ViewEvents::ContextMenuRequested>(
          [on_ctx, row_id = std::move(row_id)](Point pos) { on_ctx(pos, row_id); });
    }
    return box;
  };

  auto make_inline_editor = [design_ptr, live_drafts, inline_editor_focused, dialect, editable,
                             sqlite_note, on_hint = callbacks.on_readonly_hint](
                                const std::string& col_id, bool allow_existing_on_sqlite)
      -> std::optional<DataTableEditor> {
    if (!editable) {
      return std::nullopt;
    }
    return DataTableEditor{
        .initial_text = [design_ptr, live_drafts, col_id](const DataTableCellContext& cell) {
          return DesignCellEditorInitialText(*design_ptr, live_drafts, cell.id.row_id, col_id);
        },
        .render = [design_ptr, live_drafts, inline_editor_focused, dialect, sqlite_note, on_hint,
                   col_id, allow_existing_on_sqlite](const DataTableEditContext& edit) -> View {
          const std::string row_id = edit.cell.id.row_id;
          const bool is_draft = IsDraftRowId(row_id);
          if (!is_draft) {
            const std::size_t ridx = RowIndexFromId(row_id);
            const bool is_dropped = ridx < design_ptr->object.columns.size() &&
                                    design_ptr->IsColumnPendingDrop(ridx);
            const bool sqlite_locked = !allow_existing_on_sqlite && dialect == Dialect::Sqlite;
            if (is_dropped || sqlite_locked) {
              std::string fallback =
                  DesignCellEditorInitialText(*design_ptr, nullptr, row_id, col_id);
              std::function<void()> hint_cb;
              if (sqlite_locked && !is_dropped && on_hint) {
                hint_cb = [on_hint, sqlite_note] { on_hint(sqlite_note); };
              }
              return ReadOnlyCellEditorGuard(std::move(fallback), edit.cancel, std::move(hint_cb));
            }
          }
          const auto entered_focus = inline_editor_focused;
          return CompactTableCellEditor(
              TextField(edit.draft)
                  .Variant(TextFieldVariant::Standard)
                  .LineLimits(TextFieldLineLimits::SingleLine())
                  .VerticalAlign(TextVerticalAlign::Center)
                  .InputConfiguration({.action = TextInputAction::Done})
                  .OnChanged([draft = edit.draft, live_drafts, row_id,
                              col_id](const TextEditingValue& value) {
                    draft = value;
                    if (live_drafts) {
                      (*live_drafts)[DraftCellBufferKey(row_id, col_id)] = value.text;
                    }
                  })
                  .OnSubmitted(edit.commit)
                  .On<ViewEvents::FocusChanged>(
                      [entered_focus, commit = edit.commit](bool focused) {
                        if (!entered_focus) {
                          return;
                        }
                        if (focused) {
                          entered_focus->store(true, std::memory_order_release);
                        } else if (entered_focus->exchange(false, std::memory_order_acq_rel)) {
                          commit();
                        }
                      })
                  .With(edit.focus_target));
        },
    };
  };

  // 1. Column Name
  {
    DataTableColumn col;
    col.id = "col_name";
    col.header = loc.Get(app::strings::schema_col_name);
    col.sortable = false;
    col.width = DataTableColumnWidth{
        .initial = ResolvedDesignColumnWidth(design.column_widths, col.id, 180.0F, 80.0F, 460.0F),
        .min = 80.0F,
        .max = 460.0F,
    };
    col.render_cell = [design_ptr, name_style, draft_empty_style, draft_filled_style, edited_style,
                       del_style, draft_first_empty, draft_acc_empty, pending_del_tip, semantic,
                       wrap_cell](const DataTableCellContext& cell) -> DataTableCellContent {
      if (const auto draft_id = ParseDraftRowId(cell.id.row_id)) {
        const PendingAddColumn* add = FindDraftAddColumn(design_ptr->pending_column_adds, *draft_id);
        const std::string raw = add != nullptr ? add->name : std::string{};
        const bool is_blank = raw.empty();
        const std::string display = is_blank ? draft_first_empty : ("＋ " + raw);
        View tv = Text(SingleLineCellPreview(display))
                      .Style(is_blank ? draft_empty_style : draft_filled_style)
                      .LineLimit(1)
                      .Overflow(TextOverflow::Ellipsis);
        return DataTableCellContent{
            .view = wrap_cell(std::move(tv), WithAlpha(semantic.draft_accent, 0.08F), cell.id.row_id),
            .label = is_blank ? draft_acc_empty : raw,
        };
      }
      const std::size_t ridx = RowIndexFromId(cell.id.row_id);
      if (ridx >= design_ptr->object.columns.size()) {
        return DataTableCellContent{.view = View{}, .label = {}};
      }
      const ColumnMeta& orig = design_ptr->object.columns[ridx];
      const bool dropped = design_ptr->IsColumnPendingDrop(ridx);
      const PendingColumnEdit* edit = design_ptr->FindColumnEdit(ridx);
      const bool edited = !dropped && edit != nullptr && edit->name.has_value();
      const std::string text = edited ? *edit->name : orig.name;
      View tv = Text(SingleLineCellPreview(text.empty() ? std::string{"—"} : text))
                    .Style(dropped ? del_style : (edited ? edited_style : name_style))
                    .LineLimit(1)
                    .Overflow(TextOverflow::Ellipsis);
      if (dropped) {
        tv = std::move(tv).With(Tooltip(StringVariant(pending_del_tip)));
      } else if (edited) {
        tv = std::move(tv).With(Tooltip(StringVariant(orig.name + " -> " + text)));
      } else if (!text.empty()) {
        tv = std::move(tv).With(Tooltip(StringVariant(text)));
      }
      const Color bg = dropped ? WithAlpha(semantic.danger, 0.12F)
                               : (edited ? WithAlpha(semantic.draft_accent, 0.10F)
                                         : Color::Transparent());
      return DataTableCellContent{
          .view = wrap_cell(std::move(tv), bg, cell.id.row_id),
          .label = text,
      };
    };
    col.editor = make_inline_editor("col_name", true);
    out.push_back(std::move(col));
  }

  // 2. Column Type
  {
    DataTableColumn col;
    col.id = "col_type";
    col.header = loc.Get(app::strings::schema_col_type);
    col.sortable = false;
    col.width = DataTableColumnWidth{
        .initial = ResolvedDesignColumnWidth(design.column_widths, col.id, 150.0F, 76.0F, 400.0F),
        .min = 76.0F,
        .max = 400.0F,
    };
    col.render_cell = [design_ptr, mono_style, draft_empty_style, draft_filled_style, edited_style,
                       del_style, draft_other_empty, draft_acc_empty, pending_del_tip, sqlite_note,
                       dialect, editable, semantic,
                       wrap_cell](const DataTableCellContext& cell) -> DataTableCellContent {
      if (const auto draft_id = ParseDraftRowId(cell.id.row_id)) {
        const PendingAddColumn* add = FindDraftAddColumn(design_ptr->pending_column_adds, *draft_id);
        const std::string raw = add != nullptr ? add->type : std::string{};
        const bool is_blank = raw.empty();
        const std::string display = is_blank ? draft_other_empty : raw;
        View tv = Text(SingleLineCellPreview(display))
                      .Style(is_blank ? draft_empty_style : draft_filled_style)
                      .LineLimit(1)
                      .Overflow(TextOverflow::Ellipsis);
        return DataTableCellContent{
            .view = wrap_cell(std::move(tv), WithAlpha(semantic.draft_accent, 0.08F), cell.id.row_id),
            .label = is_blank ? draft_acc_empty : raw,
        };
      }
      const std::size_t ridx = RowIndexFromId(cell.id.row_id);
      if (ridx >= design_ptr->object.columns.size()) {
        return DataTableCellContent{.view = View{}, .label = {}};
      }
      const ColumnMeta& orig = design_ptr->object.columns[ridx];
      const std::string orig_disp = orig.type.empty() ? std::string{"ANY"} : orig.type;
      const bool dropped = design_ptr->IsColumnPendingDrop(ridx);
      const PendingColumnEdit* edit = design_ptr->FindColumnEdit(ridx);
      const bool edited = !dropped && edit != nullptr && edit->type.has_value();
      const std::string text = edited ? *edit->type : orig_disp;
      View tv = Text(SingleLineCellPreview(text.empty() ? std::string{"—"} : text))
                    .Style(dropped ? del_style : (edited ? edited_style : mono_style))
                    .LineLimit(1)
                    .Overflow(TextOverflow::Ellipsis);
      if (dropped) {
        tv = std::move(tv).With(Tooltip(StringVariant(pending_del_tip)));
      } else if (edited) {
        tv = std::move(tv).With(Tooltip(StringVariant(orig_disp + " -> " + text)));
      } else if (editable && dialect == Dialect::Sqlite) {
        tv = std::move(tv).With(Tooltip(StringVariant(sqlite_note)));
      } else if (!text.empty()) {
        tv = std::move(tv).With(Tooltip(StringVariant(text)));
      }
      const Color bg = dropped ? WithAlpha(semantic.danger, 0.12F)
                               : (edited ? WithAlpha(semantic.draft_accent, 0.10F)
                                         : Color::Transparent());
      return DataTableCellContent{
          .view = wrap_cell(std::move(tv), bg, cell.id.row_id),
          .label = text,
      };
    };
    col.editor = make_inline_editor("col_type", false);
    out.push_back(std::move(col));
  }

  // 3. Column Nullable (clickable toggle pill for drafts and non-SQLite editable columns)
  {
    DataTableColumn col;
    col.id = "col_nullable";
    col.header = loc.Get(app::strings::schema_col_nullable);
    col.sortable = false;
    col.width = DataTableColumnWidth{
        .initial = ResolvedDesignColumnWidth(design.column_widths, col.id, 108.0F, 76.0F, 180.0F),
        .min = 76.0F,
        .max = 180.0F,
    };
    col.render_cell = [design_ptr, muted_style, edited_style, del_style, yes_label, not_null_label,
                       pending_del_tip, sqlite_note, dialect, editable, spec, semantic,
                       on_toggle = callbacks.on_toggle_nullable,
                       on_ctx = callbacks.on_context_menu](
                          const DataTableCellContext& cell) -> DataTableCellContent {
      const bool is_draft = IsDraftRowId(cell.id.row_id);
      bool nullable = true;
      bool dropped = false;
      bool edited = false;
      std::string orig_label;

      if (const auto draft_id = ParseDraftRowId(cell.id.row_id)) {
        const PendingAddColumn* add = FindDraftAddColumn(design_ptr->pending_column_adds, *draft_id);
        nullable = add != nullptr ? add->nullable : true;
      } else {
        const std::size_t ridx = RowIndexFromId(cell.id.row_id);
        if (ridx >= design_ptr->object.columns.size()) {
          return DataTableCellContent{.view = View{}, .label = {}};
        }
        const ColumnMeta& orig = design_ptr->object.columns[ridx];
        dropped = design_ptr->IsColumnPendingDrop(ridx);
        const PendingColumnEdit* edit = design_ptr->FindColumnEdit(ridx);
        edited = !dropped && edit != nullptr && edit->nullable.has_value();
        nullable = edited ? *edit->nullable : orig.nullable;
        orig_label = orig.nullable ? yes_label : not_null_label;
      }

      const std::string label = nullable ? yes_label : not_null_label;
      const bool can_toggle =
          editable && !dropped && (is_draft || dialect != Dialect::Sqlite) && static_cast<bool>(on_toggle);
      View content;
      if (can_toggle) {
        const Color pill_fg =
            (is_draft || edited)
                ? semantic.draft_accent
                : (nullable ? spec.colors.on_surface_variant : spec.colors.on_surface);
        const Color pill_bg =
            (is_draft || edited) ? WithAlpha(semantic.draft_accent, 0.14F)
                                 : spec.colors.surface_container;
        const Color pill_border =
            (is_draft || edited) ? WithAlpha(semantic.draft_accent, 0.45F)
                                 : semantic.border_subtle;
        content = Row{
            Text(label)
                .Style(TextStyle{Font::System(font_size::kCaption).WithWeight(FontWeight::Medium),
                                 pill_fg})
                .LineLimit(1),
        }
                      .With(Padding{EdgeInsets::Symmetric(6.0F, 2.0F)}, CornerRadius{4.0F},
                            Background{VisualFill{pill_bg}}, Border{pill_border, 1.0F})
                      .OnClick([on_toggle, row_id = cell.id.row_id] { on_toggle(row_id); });
      } else {
        content = Text(label)
                      .Style(dropped ? del_style : (edited ? edited_style : muted_style))
                      .LineLimit(1)
                      .Overflow(TextOverflow::Ellipsis);
      }

      if (dropped) {
        content = std::move(content).With(Tooltip(StringVariant(pending_del_tip)));
      } else if (edited) {
        content = std::move(content).With(Tooltip(StringVariant(orig_label + " -> " + label)));
      } else if (!is_draft && editable && dialect == Dialect::Sqlite) {
        content = std::move(content).With(Tooltip(StringVariant(sqlite_note)));
      }

      const Color bg = dropped ? WithAlpha(semantic.danger, 0.12F)
                               : (is_draft ? WithAlpha(semantic.draft_accent, 0.08F)
                                           : (edited ? WithAlpha(semantic.draft_accent, 0.10F)
                                                     : Color::Transparent()));
      View box = Row{std::move(content)}
                     .With(Frame{.min_height = 26.0F}, CrossAlign{CrossAxisAlignment::Center},
                           Background{VisualFill{bg}});
      if (on_ctx) {
        box = std::move(box).On<ViewEvents::ContextMenuRequested>(
            [on_ctx, row_id = cell.id.row_id](Point pos) { on_ctx(pos, row_id); });
      }
      return DataTableCellContent{.view = std::move(box), .label = label};
    };
    out.push_back(std::move(col));
  }

  // 4. Primary Key (display-only)
  {
    DataTableColumn col;
    col.id = "col_pk";
    col.header = loc.Get(app::strings::schema_col_pk);
    col.sortable = false;
    col.width = DataTableColumnWidth{
        .initial = ResolvedDesignColumnWidth(design.column_widths, col.id, 72.0F, 56.0F, 140.0F),
        .min = 56.0F,
        .max = 140.0F,
    };
    col.render_cell = [design_ptr, pk_style, muted_style, del_style, pk_label, pending_del_tip,
                       semantic, wrap_cell](const DataTableCellContext& cell) -> DataTableCellContent {
      if (IsDraftRowId(cell.id.row_id)) {
        View tv = Text("—").Style(muted_style).LineLimit(1);
        return DataTableCellContent{
            .view = wrap_cell(std::move(tv), WithAlpha(semantic.draft_accent, 0.08F), cell.id.row_id),
            .label = "—",
        };
      }
      const std::size_t ridx = RowIndexFromId(cell.id.row_id);
      if (ridx >= design_ptr->object.columns.size()) {
        return DataTableCellContent{.view = View{}, .label = {}};
      }
      const ColumnMeta& orig = design_ptr->object.columns[ridx];
      const bool dropped = design_ptr->IsColumnPendingDrop(ridx);
      std::string text = "—";
      if (orig.primary_key) {
        text = orig.primary_key_order > 1
                   ? (pk_label + " #" + std::to_string(orig.primary_key_order))
                   : pk_label;
      }
      View tv = Text(text).Style(dropped ? del_style : pk_style).LineLimit(1);
      if (dropped) {
        tv = std::move(tv).With(Tooltip(StringVariant(pending_del_tip)));
      }
      const Color bg = dropped ? WithAlpha(semantic.danger, 0.12F) : Color::Transparent();
      return DataTableCellContent{
          .view = wrap_cell(std::move(tv), bg, cell.id.row_id),
          .label = text,
      };
    };
    out.push_back(std::move(col));
  }

  // 5. Default Expression
  {
    DataTableColumn col;
    col.id = "col_default";
    col.header = loc.Get(app::strings::schema_col_default);
    col.sortable = false;
    col.width = DataTableColumnWidth{
        .initial = ResolvedDesignColumnWidth(design.column_widths, col.id, 140.0F, 72.0F, 420.0F),
        .min = 72.0F,
        .max = 420.0F,
    };
    col.render_cell = [design_ptr, mono_style, draft_empty_style, draft_filled_style, edited_style,
                       del_style, draft_other_empty, draft_acc_empty, pending_del_tip, sqlite_note,
                       dialect, editable, semantic,
                       wrap_cell](const DataTableCellContext& cell) -> DataTableCellContent {
      if (const auto draft_id = ParseDraftRowId(cell.id.row_id)) {
        const PendingAddColumn* add = FindDraftAddColumn(design_ptr->pending_column_adds, *draft_id);
        const std::string raw = add != nullptr ? add->default_expr : std::string{};
        const bool is_blank = raw.empty();
        const std::string display = is_blank ? draft_other_empty : raw;
        View tv = Text(SingleLineCellPreview(display))
                      .Style(is_blank ? draft_empty_style : draft_filled_style)
                      .LineLimit(1)
                      .Overflow(TextOverflow::Ellipsis);
        return DataTableCellContent{
            .view = wrap_cell(std::move(tv), WithAlpha(semantic.draft_accent, 0.08F), cell.id.row_id),
            .label = is_blank ? draft_acc_empty : raw,
        };
      }
      const std::size_t ridx = RowIndexFromId(cell.id.row_id);
      if (ridx >= design_ptr->object.columns.size()) {
        return DataTableCellContent{.view = View{}, .label = {}};
      }
      const ColumnMeta& orig = design_ptr->object.columns[ridx];
      const bool dropped = design_ptr->IsColumnPendingDrop(ridx);
      const PendingColumnEdit* edit = design_ptr->FindColumnEdit(ridx);
      const bool edited = !dropped && edit != nullptr && edit->default_expr.has_value();
      const std::string raw = edited ? *edit->default_expr : orig.default_expr;
      const std::string disp =
          raw.empty() ? (edited ? std::string{"— (DROP)"} : std::string{"—"}) : raw;
      View tv = Text(SingleLineCellPreview(disp))
                    .Style(dropped ? del_style : (edited ? edited_style : mono_style))
                    .LineLimit(1)
                    .Overflow(TextOverflow::Ellipsis);
      if (dropped) {
        tv = std::move(tv).With(Tooltip(StringVariant(pending_del_tip)));
      } else if (edited) {
        const std::string orig_disp = orig.default_expr.empty() ? std::string{"—"} : orig.default_expr;
        tv = std::move(tv).With(Tooltip(StringVariant(orig_disp + " -> " + disp)));
      } else if (editable && dialect == Dialect::Sqlite) {
        tv = std::move(tv).With(Tooltip(StringVariant(sqlite_note)));
      } else if (!raw.empty()) {
        tv = std::move(tv).With(Tooltip(StringVariant(raw)));
      }
      const Color bg = dropped ? WithAlpha(semantic.danger, 0.12F)
                               : (edited ? WithAlpha(semantic.draft_accent, 0.10F)
                                         : Color::Transparent());
      return DataTableCellContent{
          .view = wrap_cell(std::move(tv), bg, cell.id.row_id),
          .label = raw,
      };
    };
    col.editor = make_inline_editor("col_default", false);
    out.push_back(std::move(col));
  }

  // 6. Remarks (display-only)
  {
    DataTableColumn col;
    col.id = "col_remarks";
    col.header = loc.Get(app::strings::schema_col_remarks);
    col.sortable = false;
    col.width = DataTableColumnWidth{
        .initial = ResolvedDesignColumnWidth(design.column_widths, col.id, 180.0F, 80.0F, 520.0F),
        .min = 80.0F,
        .max = 520.0F,
    };
    col.render_cell = [design_ptr, muted_style, del_style, pending_del_tip, semantic,
                       wrap_cell](const DataTableCellContext& cell) -> DataTableCellContent {
      if (IsDraftRowId(cell.id.row_id)) {
        View tv = Text("—").Style(muted_style).LineLimit(1);
        return DataTableCellContent{
            .view = wrap_cell(std::move(tv), WithAlpha(semantic.draft_accent, 0.08F), cell.id.row_id),
            .label = "—",
        };
      }
      const std::size_t ridx = RowIndexFromId(cell.id.row_id);
      if (ridx >= design_ptr->object.columns.size()) {
        return DataTableCellContent{.view = View{}, .label = {}};
      }
      const ColumnMeta& orig = design_ptr->object.columns[ridx];
      const bool dropped = design_ptr->IsColumnPendingDrop(ridx);
      const std::string& rem = orig.remarks;
      View tv = Text(rem.empty() ? std::string{"—"} : SingleLineCellPreview(rem))
                    .Style(dropped ? del_style : muted_style)
                    .LineLimit(1)
                    .Overflow(TextOverflow::Ellipsis);
      if (dropped) {
        tv = std::move(tv).With(Tooltip(StringVariant(pending_del_tip)));
      } else if (!rem.empty()) {
        tv = std::move(tv).With(Tooltip(StringVariant(rem)));
      }
      const Color bg = dropped ? WithAlpha(semantic.danger, 0.12F) : Color::Transparent();
      return DataTableCellContent{
          .view = wrap_cell(std::move(tv), bg, cell.id.row_id),
          .label = rem,
      };
    };
    out.push_back(std::move(col));
  }

  return out;
}

} // namespace dbpp
