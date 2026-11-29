#pragma once

#include <huxerui/datatable.h>
#include <huxerui/huxerui.h>
#include "app_resources.h"

import dbpp.settings;
import dbpp.i18n;
import dbpp.decoder;
import dbpp.types;
import dbpp.adbc;
import dbpp.redis;
import dbpp.driver_installer;
import dbpp.db;
import dbpp.mcp;
import dbpp.config_db;
import dbpp.instance;

#ifndef DBPP_VERSION
#define DBPP_VERSION "0.4.11"
#endif

#include "ui/theme_palette.h"
#include "ui/theme.h"
#include "ui/root.h"
#include "ui/tray.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dbpp {

inline constexpr std::string_view kRowNumberColumnId = "__dbpp_rownum";

struct LocalizedCatalog {
  std::shared_ptr<huxerui::Resources> resources;
  std::shared_ptr<SettingsModel> settings;

  [[nodiscard]] huxerui::ResourceConfiguration Config() const {
    const LanguageMode mode = settings ? settings->language.Get() : LanguageMode::System;
    const huxerui::Locale platform =
        resources ? resources->Configuration().locale : huxerui::Locale::Default();
    return huxerui::ResourceConfiguration{.locale = EffectiveLocale(mode, platform)};
  }

  [[nodiscard]] std::string Get(const huxerui::StringVariant& value) const {
    if (!resources) {
      return {};
    }
    return resources->GetString(value, Config());
  }

  template <class... Args>
  [[nodiscard]] std::string Fmt(huxerui::StringResource resource, Args&&... args) const {
    return Get(huxerui::StringVariant::Format(std::move(resource), std::forward<Args>(args)...));
  }
};

struct LocalizedPresetStrings {
  huxerui::StringResource name;
  huxerui::StringResource subtitle;
  std::optional<huxerui::StringResource> uri_placeholder;
};

struct ConnectionFormStates {
  huxerui::State<std::string> driver_slug;
  huxerui::State<huxerui::TextEditingValue> driver;
  huxerui::State<huxerui::TextEditingValue> uri;
  huxerui::State<huxerui::TextEditingValue> host;
  huxerui::State<huxerui::TextEditingValue> port;
  huxerui::State<huxerui::TextEditingValue> database;
  huxerui::State<huxerui::TextEditingValue> username;
  huxerui::State<huxerui::TextEditingValue> password;
  huxerui::State<huxerui::TextEditingValue> title;
  huxerui::State<huxerui::TextEditingValue> remark;
  huxerui::State<bool> read_only;
  huxerui::State<bool> production_mode;
  huxerui::State<bool> show_system_databases;
  huxerui::State<std::string> extra_query;
  huxerui::State<std::size_t> input_mode;
};

struct ResolvedConnectionUris {
  std::string primary_uri;
  std::string fallback_uri;
};

[[nodiscard]] ResolvedConnectionUris ResolveOrderedConnectionUris(
    const DatabasePreset& preset, std::string_view uri_field, std::string_view host,
    std::string_view port, std::string_view database, std::string_view extra_query);

struct SidebarObjectGroup {
  std::string key;
  huxerui::StringResource label;
  std::vector<const DbObject*> items;
};

struct SidebarDatabaseGroup {
  std::string name;
  bool is_system = false;
  bool is_target = false;
  bool default_open = true;
  std::size_t object_count = 0;
  std::vector<SidebarObjectGroup> groups;
  std::vector<const RoutineMeta*> procedures;
  std::vector<const RoutineMeta*> functions;
  std::vector<const TriggerMeta*> triggers;
  std::vector<const EventMeta*> events;
};

// Shared non-composable helpers (src/ui/ui_common.cpp)
std::size_t RowIndexFromId(std::string_view id);
bool IsDraftRowId(std::string_view id);
std::optional<std::uint64_t> ParseDraftRowId(std::string_view id);
const PendingInsertRow* FindDraftRow(const std::vector<PendingInsertRow>& drafts,
                                     std::uint64_t draft_id);
PendingInsertRow* FindDraftRowMutable(std::vector<PendingInsertRow>& drafts,
                                      std::uint64_t draft_id);
std::string DraftCellBufferKey(std::string_view row_id, std::string_view col_id);
const GridRow* RowAt(const std::shared_ptr<const GridSnapshot>& snapshot, std::size_t index);
std::string CellText(const std::shared_ptr<const GridSnapshot>& snapshot, std::string_view row_id,
                     std::size_t column);
std::string CellDisplayText(const std::shared_ptr<const GridSnapshot>& snapshot,
                            std::string_view row_id, std::size_t column);
bool CellIsNull(const std::shared_ptr<const GridSnapshot>& snapshot, std::string_view row_id,
                std::size_t column);
huxerui::DataTableRowSource MakeRows(const std::shared_ptr<const GridSnapshot>& snapshot);
huxerui::DataTableRowSource MakeTableRows(const std::shared_ptr<const GridSnapshot>& snapshot,
                                          const std::vector<PendingInsertRow>& drafts);
bool OpenExternalUrl(std::string_view url);
const huxerui::ImageResource& ObjectGroupIconResource(std::string_view key);
huxerui::StringResource ObjectKindResource(const DbObject& object);
std::string TypeLabel(const ColumnMeta& column);
bool IsBlobColumn(const ColumnMeta& column);
bool ContainsIgnoreCaseAscii(std::string_view haystack, std::string_view needle);
std::string_view StripLeadingV(std::string_view text);
std::string UriDisplayName(std::string_view uri);
std::string TrimmedSql(std::string_view text);
std::string NormalizeToastMessage(std::string_view text);
bool IsLikelyErrorMessage(std::string_view text);
NotifyFn MakeNotify(huxerui::ToastHandle toast,
                    std::shared_ptr<std::optional<huxerui::LayerId>> last_toast_id);
std::int64_t SafePageOffset(std::int64_t page, std::int64_t page_size);
std::string FormatGlobalRowNumber(std::int64_t base_offset, std::size_t row_index);
huxerui::DataTableColumn MakeRowNumberColumn(
    std::int64_t base_offset, std::size_t row_count,
    const std::unordered_map<std::string, float>& column_widths, huxerui::Color muted_color,
    huxerui::Color draft_color, std::vector<std::size_t> pending_deletes = {},
    huxerui::Color delete_color = huxerui::Color::Transparent());
std::vector<huxerui::DataTableColumn> BuildReadOnlyColumns(
    const std::vector<std::string>& names, const std::shared_ptr<const GridSnapshot>& snapshot,
    const std::unordered_map<std::string, float>& column_widths, huxerui::Color text_color,
    huxerui::Color null_color, std::int64_t base_offset, huxerui::Color muted_color,
    std::function<void(huxerui::Point, std::size_t, std::size_t)> on_context_menu = {});
LocalizedPresetStrings DatabasePresetStrings(const DatabasePreset& preset);
std::pair<huxerui::StringResource, huxerui::StringResource> ThemePresetStrings(ThemePreset preset);
huxerui::View WithDialogTheme(const AppThemeConfig& config, LanguageMode language_mode,
                              bool system_dark, huxerui::View content);
std::optional<std::size_t> FindMatchingSessionIndex(const ConnectionProfile& profile,
                                                    const std::vector<DbSession>& sessions,
                                                    const std::vector<bool>& claimed);
bool PersistConnectionProfileList(const std::shared_ptr<ConfigDbService>& config_db,
                                  const std::string& profiles_path,
                                  const std::vector<ConnectionProfile>& list);
bool PersistSavedQueryList(const std::shared_ptr<ConfigDbService>& config_db,
                           const std::string& db_path, const std::vector<SavedQuery>& list);
void ExportSqlWithPicker(std::shared_ptr<AdbcSession> adbc, std::string sql,
                         ExportFormat format, std::string suggested_name,
                         std::shared_ptr<huxerui::FilePicker> picker,
                         huxerui::TaskScope tasks, NotifyFn notify,
                         LocalizedCatalog loc, std::string sql_table_name = {});
void AppendDataExportMenuEntries(std::vector<huxerui::MenuEntry>& entries,
                                 std::shared_ptr<AdbcSession> adbc, std::string export_sql,
                                 std::string base_name, std::string sql_table_name,
                                 std::shared_ptr<huxerui::FilePicker> picker,
                                 huxerui::TaskScope tasks, NotifyFn notify,
                                 LocalizedCatalog loc);
void AppendDataImportMenuEntries(
    std::vector<huxerui::MenuEntry>& entries, const std::shared_ptr<huxerui::FilePicker>& picker,
    const std::shared_ptr<AdbcSession>& adbc_ptr, std::string target_table_name,
    std::string target_catalog, std::string target_schema, bool is_production,
    std::string prod_conn_name, const huxerui::DialogHandle& dialogs, const huxerui::TaskScope& tasks,
    NotifyFn notify, LocalizedCatalog loc, std::function<void()> on_done,
    AppThemeConfig theme_config, LanguageMode language_mode, bool system_dark);

// Shared UI composables (src/ui/ui_common.cpp)
huxerui::View TableEmptyState(huxerui::StringVariant text);
huxerui::View BigEmptyState(std::function<void()> open_new);
huxerui::View PageSizePopup(huxerui::PopupContext popup, std::int64_t current_size,
                            std::function<void(std::int64_t)> on_apply);
huxerui::View AuditDurationBadge(std::int64_t elapsed_us);
huxerui::View AuditCommandBadge(std::string executed_command, NotifyFn notify);
huxerui::View PageNumberInput(std::int64_t current_page_one_based,
                              std::optional<std::int64_t> max_page_one_based, bool enabled,
                              std::function<void(std::int64_t)> on_go_zero_based, NotifyFn notify);
huxerui::View CompactPagerControls(std::int64_t current_page,
                                   std::optional<std::int64_t> total_pages, bool has_next,
                                   bool enabled, std::uint64_t sync_version,
                                   std::function<void(std::int64_t)> on_go_page, NotifyFn notify);
huxerui::View BottomStatusBar(huxerui::Views items);

// Sidebar grouping helpers (src/ui/sidebar_groups.cpp)
struct SidebarConnectionEntry {
  std::string key;
  std::optional<ConnectionProfile> profile;
  const DbSession* session = nullptr;
};
struct SidebarConnectionList {
  std::vector<SidebarConnectionEntry> candidates;
  std::vector<std::string> natural_keys;
  std::vector<SidebarConnectionEntry> ordered_entries;
};
SidebarConnectionList AssembleSidebarConnections(
    const std::vector<ConnectionProfile>& saved_profiles, const std::vector<DbSession>& sessions,
    const std::vector<std::string>& custom_order);
bool DatabaseBucketHasSelectedTable(const DbSession& session,
                                    const SidebarDatabaseGroup& db_bucket,
                                    const WorkspaceTab* active_tab);
std::vector<SidebarObjectGroup> GroupObjectItems(
    Dialect dialect, const std::vector<const DbObject*>& items);
std::vector<SidebarObjectGroup> GroupSessionObjects(const DbSession& session);
bool SessionHasMultipleSchemas(const DbSession& session);
bool SessionUsesDatabaseHierarchy(const DbSession& session);
std::vector<SidebarDatabaseGroup> GroupSessionDatabases(const DbSession& session);

// Connection & confirmation dialogs (src/ui/connection_dialogs.cpp)
huxerui::View ConnectionFormFields(
    const DatabasePreset& preset, const std::string& active_preset_placeholder,
    const ConnectionFormStates& form, const std::vector<AdbcDriverInfo>& driver_list,
    bool can_pick_file, std::function<void()> pick_local_file,
    std::function<void()> on_password_submit, huxerui::StringVariant name_placeholder);
huxerui::View EditConnectionProfileDialog(
    huxerui::DialogContext dialog, std::optional<ConnectionProfile> original_profile,
    ConnectionProfile initial_values, std::optional<std::uint64_t> active_session_id,
    huxerui::State<AppModel> app, huxerui::State<WorkspaceModel> workspace,
    huxerui::State<std::vector<ConnectionProfile>> profiles, std::string profiles_path,
    huxerui::TaskScope tasks, NotifyFn notify);
huxerui::View ProductionWriteConfirmDialog(
    huxerui::DialogContext dialog, std::string connection_name, std::string action_summary,
    std::function<void()> on_confirm);
huxerui::View DeleteSavedProfileDialog(
    huxerui::DialogContext dialog, ConnectionProfile profile, std::string display_name,
    huxerui::State<std::vector<ConnectionProfile>> profiles, std::string profiles_path,
    NotifyFn notify);
huxerui::View ConfirmCloseTabsDialog(huxerui::DialogContext dialog, huxerui::State<AppModel> app,
                                     huxerui::State<WorkspaceModel> workspace,
                                     std::vector<std::uint64_t> tab_ids, std::size_t draft_count);
huxerui::View CloseConfirmDialog(huxerui::DialogContext dialog,
                                 std::shared_ptr<TrayRuntime> tray_runtime,
                                 huxerui::State<bool> close_dialog_open);

struct WriteGuardContext {
  bool read_only = false;
  bool production_mode = false;
  std::string connection_name;
  huxerui::DialogHandle dialogs;
  NotifyFn notify;
  LocalizedCatalog loc;
  AppThemeConfig theme_config;
  LanguageMode language_mode = LanguageMode::System;
  bool system_dark = false;
};

void RunGuardedWrite(const WriteGuardContext& guard, std::string action_summary,
                     std::function<void()> on_proceed);

[[nodiscard]] bool HasLikelySqlParameters(std::string_view sql);

// Record & cell edit dialogs (src/ui/table_edit_dialog.cpp)
void LaunchTableFileImport(
    ExportFormat format, const std::shared_ptr<huxerui::FilePicker>& picker,
    const std::shared_ptr<AdbcSession>& adbc_ptr, std::string target_table_name,
    std::string target_catalog, std::string target_schema, bool is_production,
    std::string prod_conn_name, const huxerui::DialogHandle& dialogs,
    const huxerui::TaskScope& tasks, NotifyFn notify, LocalizedCatalog loc,
    std::function<void()> on_done, AppThemeConfig theme_config, LanguageMode language_mode,
    bool system_dark);
void LaunchDatabaseSqlExport(
    const std::shared_ptr<huxerui::FilePicker>& picker,
    const std::shared_ptr<AdbcSession>& adbc_ptr, SqlDumpOptions options,
    std::string suggested_name, const huxerui::TaskScope& tasks, NotifyFn notify,
    LocalizedCatalog loc);
void LaunchDatabaseSqlImport(
    const std::shared_ptr<huxerui::FilePicker>& picker,
    const std::shared_ptr<AdbcSession>& adbc_ptr, std::string target_database,
    bool is_production, std::string prod_conn_name, const huxerui::DialogHandle& dialogs,
    const huxerui::TaskScope& tasks, NotifyFn notify, LocalizedCatalog loc,
    std::function<void()> on_done, AppThemeConfig theme_config, LanguageMode language_mode,
    bool system_dark);
void AppendDatabaseIoMenuEntries(
    std::vector<huxerui::MenuEntry>& entries,
    const std::shared_ptr<huxerui::FilePicker>& picker,
    const std::shared_ptr<AdbcSession>& adbc_ptr, std::string target_database,
    std::string suggested_base, bool read_only, bool is_production, std::string prod_conn_name,
    const huxerui::DialogHandle& dialogs, const huxerui::TaskScope& tasks, NotifyFn notify,
    LocalizedCatalog loc, std::function<void()> on_done, AppThemeConfig theme_config,
    LanguageMode language_mode, bool system_dark);
void AppendTableIoMenuEntries(
    std::vector<huxerui::MenuEntry>& entries,
    const std::shared_ptr<huxerui::FilePicker>& picker,
    const std::shared_ptr<AdbcSession>& adbc_ptr, DbObject object, std::string display_label,
    bool read_only, bool is_production, std::string prod_conn_name,
    const huxerui::DialogHandle& dialogs, const huxerui::TaskScope& tasks, NotifyFn notify,
    LocalizedCatalog loc, std::function<void()> on_done, AppThemeConfig theme_config,
    LanguageMode language_mode, bool system_dark);
void ApplyDraftCellValue(const huxerui::State<WorkspaceModel>& workspace, std::uint64_t tab_id,
                         std::string_view row_id, std::string_view col_id,
                         const std::string& value);
void FlushLiveTableEdits(
    const huxerui::State<AppModel>& app, const huxerui::State<WorkspaceModel>& workspace,
    std::uint64_t tab_id,
    const std::shared_ptr<std::unordered_map<std::string, std::string>>& live);
void HandleTableEditSubmitted(
    const huxerui::DialogHandle& dialogs, const huxerui::State<AppModel>& app,
    const huxerui::State<WorkspaceModel>& workspace, const huxerui::TaskScope& tasks,
    std::uint64_t tab_id, const huxerui::DataTableEditRequest& edit, bool is_production,
    const std::string& prod_conn_name, AppThemeConfig theme_config, LanguageMode language_mode,
    bool system_dark, const NotifyFn& notify);
huxerui::View EditCellDialog(huxerui::DialogContext dialog, huxerui::State<AppModel> app,
                             huxerui::State<WorkspaceModel> workspace, std::uint64_t tab_id,
                             std::size_t row_index, std::size_t column_index,
                             huxerui::TaskScope tasks, NotifyFn notify);
huxerui::View NullValueBadge(huxerui::Color null_color, bool strikethrough = false);
huxerui::View CompactTableCellEditor(huxerui::View field);
huxerui::View RedisTypeFilterButton(
    const huxerui::MenuHandle& menu, const huxerui::ViewHandle& anchor,
    const LocalizedCatalog& loc, const std::string& current_type, bool enabled,
    float height, std::function<void(std::string)> on_select);
huxerui::View TableSortButton(
    const huxerui::MenuHandle& menu, const huxerui::ViewHandle& anchor,
    const LocalizedCatalog& loc, const std::vector<ColumnMeta>& sort_cols,
    const std::optional<huxerui::DataTableSort>& current_sort, bool enabled, float height,
    std::function<void(std::optional<huxerui::DataTableSort>)> on_select);
huxerui::View RedisViewModeSwitch(
    RedisBrowserViewMode mode, bool enabled, float height,
    std::function<void(RedisBrowserViewMode)> on_change);
huxerui::View RedisDelimiterFilterButton(
    const huxerui::MenuHandle& menu, const huxerui::ViewHandle& anchor,
    const huxerui::DialogHandle& dialogs, const LocalizedCatalog& loc,
    const std::string& current_delim, bool enabled, float height,
    AppThemeConfig theme_config, LanguageMode language_mode, bool system_dark,
    std::function<void(std::string)> on_select);
huxerui::View RedisTreeWorkspace(
    huxerui::State<AppModel> app, huxerui::State<WorkspaceModel> workspace, std::uint64_t tab_id,
    std::uint64_t reload_token, huxerui::TaskScope tasks, NotifyFn notify,
    AppThemeConfig theme_config, LanguageMode language_mode, bool system_dark);
struct NewRedisKeyInput {
  std::string key;
  std::string type;
  std::string value;
  std::string ttl;
};
huxerui::View CustomDelimiterDialog(huxerui::DialogContext dialog, std::string initial_delim,
                                    std::function<void(std::string)> on_apply);
huxerui::View RenameKeyDialog(huxerui::DialogContext dialog, std::string old_key,
                              std::function<void(std::string)> on_apply);
huxerui::View AddRedisKeyDialog(huxerui::DialogContext dialog,
                                std::function<void(NewRedisKeyInput)> on_submit);
void ShowReadOnlyCellContextMenu(
    huxerui::Point position, const huxerui::MenuHandle& menu,
    const std::shared_ptr<huxerui::Clipboard>& clipboard, const std::string& cell_display,
    const std::string& row_tsv, const NotifyFn& notify, const LocalizedCatalog& loc,
    std::function<void()> on_inspect_value = {});
huxerui::View DecoderSelectorButton(
    const huxerui::MenuHandle& menu, const huxerui::ViewHandle& anchor,
    const LocalizedCatalog& loc, ValueDecoderKind current, ValueDecoderKind suggested,
    bool enabled, float height, std::function<void(ValueDecoderKind)> on_select);
huxerui::View DecodedValuePreviewBox(const DecodedValueResult& decoded, int min_lines,
                                     int max_lines);
huxerui::View ValueDecodeDialog(huxerui::DialogContext dialog, std::string title,
                                std::string raw_value,
                                std::shared_ptr<huxerui::Clipboard> clipboard, NotifyFn notify);
void ShowTableCellContextMenu(
    huxerui::Point position, const huxerui::MenuHandle& menu,
    const huxerui::DialogHandle& dialogs,
    const std::shared_ptr<huxerui::Clipboard>& clipboard,
    const huxerui::State<AppModel>& app, const huxerui::State<WorkspaceModel>& workspace,
    std::uint64_t tab_id, std::size_t row_index, std::size_t col_index, Dialect dialect,
    bool is_redis, bool can_edit_cell, bool can_modify_row, bool is_pending_delete,
    bool can_set_null, bool is_production, const std::string& prod_conn_name,
    const std::string& cell_display, const std::string& row_tsv, const ColumnMeta& col_meta,
    const CellValue& raw_cell, const huxerui::TaskScope& tasks, const NotifyFn& notify,
    const AppThemeConfig& theme_config, LanguageMode language_mode, bool system_dark,
    const huxerui::Color& danger_tint, const LocalizedCatalog& loc,
    const std::function<void()>& add_draft_row,
    const std::function<void(std::string)>& apply_filter_sql);

// Schema / DDL dialogs (src/ui/schema_dialogs.cpp & src/ui/schema_tables.cpp)
huxerui::View SchemaSectionPill(std::string label, bool selected, std::function<void()> on_click,
                                const huxerui::ThemeSpec& spec,
                                const dbpp::ui::SemanticColors& semantic);
huxerui::DataTableRowSource MakeSequentialRows(std::size_t count);
huxerui::DataTableRowSource MakeDesignColumnRows(std::size_t existing_count,
                                                 const std::vector<PendingAddColumn>& adds);
void FlushLiveDesignEdits(
    const huxerui::State<AppModel>& app, const huxerui::State<WorkspaceModel>& workspace,
    std::uint64_t tab_id,
    const std::shared_ptr<std::unordered_map<std::string, std::string>>& live);
struct EditableDesignColumnsCallbacks {
  std::function<void(huxerui::Point, std::string)> on_context_menu;
  std::function<void(std::string)> on_toggle_nullable;
  std::function<void(std::string)> on_readonly_hint;
};
std::vector<huxerui::DataTableColumn> BuildEditableDesignColumnsTable(
    Dialect dialect, const TableDesignModel& design, bool editable, const huxerui::ThemeSpec& spec,
    const dbpp::ui::SemanticColors& semantic, const LocalizedCatalog& loc,
    std::shared_ptr<std::unordered_map<std::string, std::string>> live_drafts,
    std::shared_ptr<std::atomic<bool>> inline_editor_focused,
    EditableDesignColumnsCallbacks callbacks);
std::vector<huxerui::DataTableColumn> BuildSchemaColumnsTable(
    const std::vector<ColumnMeta>& cols,
    const std::unordered_map<std::string, float>& column_widths,
    const huxerui::ThemeSpec& spec, const dbpp::ui::SemanticColors& semantic,
    const LocalizedCatalog& loc,
    std::function<void(huxerui::Point, std::size_t, std::size_t)> on_context_menu = {});
std::vector<huxerui::DataTableColumn> BuildSchemaForeignKeysTable(
    const std::vector<ForeignKeyMeta>& fks,
    const std::unordered_map<std::string, float>& column_widths,
    const huxerui::ThemeSpec& spec, const dbpp::ui::SemanticColors& semantic,
    const LocalizedCatalog& loc,
    std::function<void(huxerui::Point, std::size_t)> on_context_menu = {});
std::vector<huxerui::DataTableColumn> BuildSchemaIndexesTable(
    const std::vector<IndexMeta>& indexes,
    const std::unordered_map<std::string, float>& widths, const huxerui::ThemeSpec& spec,
    const LocalizedCatalog& loc,
    std::function<void(huxerui::Point, std::size_t, std::size_t)> on_context_menu = {});
std::vector<huxerui::DataTableColumn> BuildSchemaTriggersTable(
    const std::vector<TriggerMeta>& triggers,
    const std::unordered_map<std::string, float>& widths, const huxerui::ThemeSpec& spec,
    const LocalizedCatalog& loc,
    std::function<void(huxerui::Point, std::size_t, std::size_t)> on_context_menu = {});
huxerui::View ObjectSchemaDialog(huxerui::DialogContext dialog, std::shared_ptr<AdbcSession> adbc,
                                 std::uint64_t session_id, DbObject object,
                                 std::string display_label, std::string qualified_name,
                                 huxerui::State<AppModel> app,
                                 huxerui::State<WorkspaceModel> workspace,
                                 huxerui::TaskScope tasks, NotifyFn notify);
huxerui::View DropObjectDialog(huxerui::DialogContext dialog, std::shared_ptr<AdbcSession> adbc,
                               std::uint64_t session_id, DbObject object, std::string display_label,
                               std::string drop_sql, huxerui::State<AppModel> app,
                               huxerui::State<WorkspaceModel> workspace, huxerui::TaskScope tasks,
                               NotifyFn notify);

// Top-level dialogs & workspace views
huxerui::View AdbcManagerDialog(huxerui::DialogContext dialog, AdbcManagerContext context);
huxerui::View ConnectDialog(huxerui::DialogContext dialog, ConnectContext context);
huxerui::View Sidebar(
    huxerui::State<AppModel> app, huxerui::State<WorkspaceModel> workspace,
    huxerui::State<std::vector<ConnectionProfile>> profiles,
    huxerui::State<std::vector<SavedQuery>> saved_queries, std::string profiles_path,
    huxerui::TaskScope tasks, NotifyFn notify, AppThemeConfig theme_config,
    LanguageMode language_mode, bool system_dark,
    std::function<void(ConnectionProfile)> connect_profile);
huxerui::View TableBrowserPage(
    huxerui::State<AppModel> app, huxerui::State<WorkspaceModel> workspace, std::uint64_t tab_id,
    huxerui::TaskScope tasks, NotifyFn notify, AppThemeConfig theme_config,
    LanguageMode language_mode, bool system_dark);
huxerui::View TableDesignPage(
    huxerui::State<AppModel> app, huxerui::State<WorkspaceModel> workspace, std::uint64_t tab_id,
    huxerui::TaskScope tasks, NotifyFn notify, AppThemeConfig theme_config,
    LanguageMode language_mode, bool system_dark);
void ExecuteSqlTabStatements(
    const huxerui::State<AppModel>& app, const huxerui::State<WorkspaceModel>& workspace,
    const std::shared_ptr<SettingsModel>& settings, std::uint64_t tab_id,
    const huxerui::TaskScope& tasks, NotifyFn notify, const LocalizedCatalog& loc,
    std::vector<std::string> statements, std::int64_t requested_page = 0,
    std::int64_t override_page_size = 0, bool from_editor = true,
    std::vector<PreparedParamValue> bound_params = {});
void ExecuteSqlTabQuery(const huxerui::State<AppModel>& app,
                        const huxerui::State<WorkspaceModel>& workspace,
                        const std::shared_ptr<SettingsModel>& settings, std::uint64_t tab_id,
                        const huxerui::TaskScope& tasks, NotifyFn notify,
                        const LocalizedCatalog& loc, std::int64_t requested_page,
                        bool from_editor, std::int64_t override_page_size,
                        std::vector<PreparedParamValue> bound_params = {});
std::int64_t Utf8ByteOffsetToUtf16Offset(std::string_view utf8, std::size_t byte_offset);
std::size_t Utf16OffsetToUtf8ByteOffset(std::string_view utf8, std::int64_t utf16_offset);
std::string ExtractSelectedTextByLineCol(std::string_view utf8,
                                         const SqlCodeSelection& selection);
std::vector<SqlStatementSpan> SplitExecutableScriptSpans(std::string_view script,
                                                         Dialect dialect);
std::vector<std::string> StatementsStartingOnLine(std::string_view script, Dialect dialect,
                                                  std::uint32_t target_line);
huxerui::View SqlCodeEditorWithGutter(
    std::uint64_t tab_id, std::uint64_t editor_revision, const std::string& text,
    Dialect dialect, bool can_execute, std::function<void(std::string)> on_text_changed,
    std::function<void(SqlCodeSelection)> on_selection_changed,
    std::function<void(std::vector<std::string>)> on_run_statements);
huxerui::View SqlPage(huxerui::State<AppModel> app, huxerui::State<WorkspaceModel> workspace,
                      huxerui::State<std::vector<ConnectionProfile>> profiles,
                      huxerui::State<std::vector<SavedQuery>> saved_queries,
                      std::string profiles_path, std::uint64_t tab_id, huxerui::TaskScope tasks,
                      NotifyFn notify, AppThemeConfig theme_config, LanguageMode language_mode,
                      bool system_dark);
huxerui::View SaveQueryDialog(
    huxerui::DialogContext dialog, std::optional<SavedQuery> existing, std::string connection_key,
    std::string initial_database, std::string initial_name, std::string initial_sql,
    huxerui::State<std::vector<SavedQuery>> saved_queries, std::string db_path, NotifyFn notify);
huxerui::View SqlParametersDialog(
    huxerui::DialogContext dialog, std::vector<QueryParameterMeta> parameters,
    std::function<void(std::vector<PreparedParamValue>)> on_execute);

// Sidebar expandable sub-tree helpers (src/ui/sidebar_tree.cpp)
void AppendTableSubtreeRows(
    huxerui::Views& tree_rows, const DbSession& session, const DbObject& object,
    const std::string& node_key, int base_indent,
    const huxerui::State<std::unordered_map<std::string, bool>>& node_open_overrides,
    const huxerui::State<AppModel>& app, const huxerui::State<WorkspaceModel>& workspace,
    const huxerui::MenuHandle& menu, const std::shared_ptr<huxerui::Clipboard>& clipboard,
    const NotifyFn& notify, const LocalizedCatalog& loc, const huxerui::ThemeSpec& spec,
    const dbpp::ui::SemanticColors& semantic,
    const std::function<void(std::string, huxerui::StringResource)>& copy_text);
void AppendDatabaseExtraGroups(
    huxerui::Views& tree_rows, const DbSession& session, const SidebarDatabaseGroup& db_bucket,
    const std::string& db_key, int group_indent,
    const huxerui::State<std::unordered_map<std::string, bool>>& node_open_overrides,
    const huxerui::State<AppModel>& app, const huxerui::State<WorkspaceModel>& workspace,
    const huxerui::State<std::vector<SavedQuery>>& saved_queries, const std::string& db_path,
    const std::shared_ptr<ConfigDbService>& config_db, const huxerui::MenuHandle& menu,
    const huxerui::DialogHandle& dialogs, const std::shared_ptr<huxerui::Clipboard>& clipboard,
    const NotifyFn& notify, const LocalizedCatalog& loc, const huxerui::ThemeSpec& spec,
    const dbpp::ui::SemanticColors& semantic, AppThemeConfig theme_config,
    LanguageMode language_mode, bool system_dark,
    const std::function<void(std::string, huxerui::StringResource)>& copy_text);
huxerui::View AllTabsPopup(
    huxerui::PopupContext popup, huxerui::State<AppModel> app,
    huxerui::State<WorkspaceModel> workspace,
    std::function<void(std::vector<std::uint64_t>)> request_close_tabs);
huxerui::View SettingsPage(NotifyFn notify,
                           std::function<void(std::int64_t)> on_page_size_applied = {});

} // namespace dbpp
