#include "ui/ui_common.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <ranges>

namespace dbpp {

using namespace huxerui;
using namespace dbpp::ui;

namespace {

struct ConnectionDragPayload {
  std::string key;
  std::string label;
};

} // namespace

[[huxerui::composable]] View Sidebar(
    State<AppModel> app, State<WorkspaceModel> workspace,
    State<std::vector<ConnectionProfile>> profiles,
    State<std::vector<SavedQuery>> saved_queries, std::string profiles_path, TaskScope tasks,
    NotifyFn notify, AppThemeConfig theme_config, LanguageMode language_mode, bool system_dark,
    std::function<void(ConnectionProfile)> connect_profile) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  const auto config_db = UseService<ConfigDbService>();
  const LocalizedCatalog loc{UseService<Resources>(), UseService<SettingsModel>()};
  const auto menu = UseMenu();
  const auto dialogs = UseDialog();
  const auto picker = UseService<FilePicker>();
  const auto clipboard = UseApplication().Clipboard();
  const AppModel& model = app.Get();
  const WorkspaceTab* active_tab = workspace.Get().ActiveTab();
  auto collapsed_sessions = UseState(std::vector<std::uint64_t>{});
  auto collapsed_groups = UseState(std::vector<std::string>{});
  auto db_open_overrides = UseState(std::unordered_map<std::string, bool>{});
  auto node_open_overrides = UseState(std::unordered_map<std::string, bool>{});
  auto custom_order = UseState(std::vector<std::string>{});
  auto drop_hover_key = UseState(std::string{});
  auto conn_search = UseState(TextEditingValue{});

  const auto make_conn_badge = [&](bool prod, bool ro) -> View {
    if (!prod && !ro) {
      return View{};
    }
    Views pills;
    if (prod) {
      pills.Add(StatusBadge(loc.Get(app::strings::badge_prod), semantic.danger,
                            semantic.danger_container, WithAlpha(semantic.danger, 0.35F)));
    }
    if (ro) {
      pills.Add(StatusBadge(loc.Get(app::strings::badge_ro), semantic.warning,
                            semantic.warning_container, WithAlpha(semantic.warning, 0.35F)));
    }
    return Row{std::move(pills)}.With(Spacing{3.0F}, CrossAlign{CrossAxisAlignment::Center});
  };

  const auto copy_text = [clipboard, notify, loc](std::string text, StringResource label_res) {
    if (clipboard && clipboard->SupportsSynchronousText() && clipboard->WriteText(text)) {
      if (notify) {
        notify(loc.Fmt(app::strings::toast_copied, loc.Get(label_res)));
      }
    } else if (notify) {
      notify(loc.Get(app::strings::toast_clipboard_unsupported));
    }
  };

  const auto& collapsed_session_ids = collapsed_sessions.Get();
  const auto& collapsed_group_keys = collapsed_groups.Get();
  const auto& db_open_map = db_open_overrides.Get();
  const auto& node_open_map = node_open_overrides.Get();
  const std::string& hovered_drop_key = drop_hover_key.Get();

  // Assemble saved profiles and live sessions in one unified order so
  // clicking a connection connects/expands in place without shifting rows.
  const SidebarConnectionList conn_list =
      AssembleSidebarConnections(profiles.Get(), model.sessions, custom_order.Get());
  const std::vector<SidebarConnectionEntry>& candidates = conn_list.candidates;
  const std::vector<std::string>& natural_keys = conn_list.natural_keys;
  const std::vector<SidebarConnectionEntry>& ordered_entries = conn_list.ordered_entries;

  const auto reorder_connections = [profiles, profiles_path, config_db, custom_order, notify, loc,
                                    natural_keys, candidates](std::string from_key,
                                                              std::string to_key) {
    const std::vector<std::string> next_order =
        ReorderConnectionKeys(natural_keys, custom_order.Get(), from_key, to_key);
    custom_order = next_order;

    std::vector<ConnectionProfile> reordered_profiles;
    reordered_profiles.reserve(profiles.Get().size());
    for (const std::string& key : next_order) {
      for (const SidebarConnectionEntry& entry : candidates) {
        if (entry.key == key && entry.profile.has_value()) {
          reordered_profiles.push_back(*entry.profile);
          break;
        }
      }
    }
    if (reordered_profiles != profiles.Get()) {
      profiles = reordered_profiles;
      if (!PersistConnectionProfileList(config_db, profiles_path, reordered_profiles) && notify) {
        notify(loc.Get(app::strings::toast_save_order_failed));
      }
    }
  };

  const auto make_drag_preview = [spec, semantic](const std::string& label) {
    return [label, spec, semantic] {
      return Text(label)
          .Style(TextStyle{Font::System(font_size::kChip).WithWeight(FontWeight::SemiBold),
                           spec.colors.on_surface})
          .LineLimit(1)
          .Overflow(TextOverflow::Ellipsis)
          .With(Padding{EdgeInsets::Symmetric(10.0F, 5.0F)},
                Background{VisualFill{spec.colors.surface_container_highest}},
                Border{semantic.border_strong, 1.0F}, CornerRadius{6.0F});
    };
  };

  const std::string conn_query = TrimmedSql(conn_search.Get().text);

  Views tree_rows;
  for (const SidebarConnectionEntry& entry : ordered_entries) {
    if (!conn_query.empty()) {
      const std::string entry_name =
          entry.session != nullptr
              ? entry.session->name
              : (entry.profile->name.empty() ? UriDisplayName(entry.profile->uri)
                                             : entry.profile->name);
      const std::string entry_uri =
          entry.session != nullptr ? entry.session->uri : entry.profile->uri;
      const std::string entry_driver =
          entry.session != nullptr ? entry.session->driver_path : entry.profile->driver_path;
      if (!ContainsIgnoreCaseAscii(entry_name, conn_query) &&
          !ContainsIgnoreCaseAscii(entry_uri, conn_query) &&
          !ContainsIgnoreCaseAscii(entry_driver, conn_query) &&
          !(entry.profile && ContainsIgnoreCaseAscii(entry.profile->remark, conn_query)) &&
          !(entry.session && ContainsIgnoreCaseAscii(entry.session->remark, conn_query))) {
        continue;
      }
    }
    const std::string& entry_key = entry.key;
    const bool is_drop_hover = hovered_drop_key == entry_key;
    const Color drop_border = is_drop_hover ? spec.colors.primary : Color::Transparent();

    if (entry.session == nullptr) {
      const ConnectionProfile& profile = *entry.profile;
      const std::string display_name =
          profile.name.empty() ? UriDisplayName(profile.uri) : profile.name;
      const auto open_edit_profile_dialog = [dialogs, profile, app, workspace, profiles,
                                             profiles_path, tasks, notify, theme_config,
                                             language_mode, system_dark] {
        dialogs.Show([profile, app, workspace, profiles, profiles_path, tasks, notify,
                      theme_config, language_mode, system_dark](DialogContext dialog) {
          return WithDialogTheme(
              theme_config, language_mode, system_dark,
              EditConnectionProfileDialog(dialog, profile, profile, std::nullopt, app, workspace,
                                          profiles, profiles_path, tasks, notify));
        });
      };
      const auto open_delete_profile_dialog = [dialogs, profile, display_name, profiles,
                                               profiles_path, notify, theme_config, language_mode,
                                               system_dark] {
        dialogs.Show([profile, display_name, profiles, profiles_path, notify, theme_config,
                      language_mode, system_dark](DialogContext dialog) {
          return WithDialogTheme(theme_config, language_mode, system_dark,
                                 DeleteSavedProfileDialog(dialog, profile, display_name, profiles,
                                                          profiles_path, notify));
        });
      };

      const auto fail_it =
          model.failed_connections.find(ConnectionFailureKey(profile.driver_path, profile.uri));
      const bool has_failed = fail_it != model.failed_connections.end();
      View unopened_row =
          TreeRow(TreeRowOptions{
                      .prefix = {},
                      .label = display_name,
                      .trailing_text = {},
                      .indent_level = 0,
                      .selected = false,
                      .emphasize = false,
                      .active_hint = false,
                      .muted = true,
                      .prefix_color = std::nullopt,
                      .status_dot = has_failed
                                        ? semantic.status_failed
                                        : WithAlpha(spec.colors.on_surface_variant, 0.45F),
                      .leading_icon =
                          DatabaseIcon(DetectDatabaseBrand(profile.driver_path, profile.uri), 15.0F),
                      .expanded = false,
                      .badge = make_conn_badge(profile.production_mode, profile.read_only),
                  },
                  [connect_profile, profile] { connect_profile(profile); })
              .With(Grow(1.0F),
                    DragSource(ConnectionDragPayload{entry_key, display_name},
                               make_drag_preview(display_name),
                               DragGesture{.minimum_distance = 6.0F}))
              .On<DragSourceEvents::Ended>(
                  [drop_hover_key](const DragDropResult&) { drop_hover_key = std::string{}; })
              .On<DragSourceEvents::Canceled>(
                  [drop_hover_key](const DragEvent&) { drop_hover_key = std::string{}; })
              .On<ViewEvents::ContextMenuRequested>(
                  [menu, loc, connect_profile, profile, copy_text, open_edit_profile_dialog,
                   open_delete_profile_dialog, danger = semantic.status_failed](Point position) {
                    menu.ShowAt(position, {
                        MenuItem(app::images::connect, loc.Get(app::strings::sidebar_ctx_connect),
                                 [connect_profile, profile] { connect_profile(profile); }),
                        MenuItem(app::images::edit, loc.Get(app::strings::sidebar_ctx_edit_conn),
                                 open_edit_profile_dialog),
                        MenuSection{},
                        MenuItem(app::images::copy, loc.Get(app::strings::sidebar_ctx_copy_uri),
                                 [copy_text, uri = profile.uri] {
                                   copy_text(uri, app::strings::sidebar_copy_uri_label);
                                 }),
                        MenuSection{},
                        MenuItem(app::images::trash,
                                 loc.Get(app::strings::sidebar_ctx_delete_profile),
                                 open_delete_profile_dialog)
                            .IconTint(danger),
                    });
                  });
      if ((has_failed && !fail_it->second.empty()) || !profile.remark.empty()) {
        std::string tip = profile.remark;
        if (has_failed && !fail_it->second.empty()) {
          if (!tip.empty()) tip += "\n";
          tip += fail_it->second;
        }
        unopened_row = std::move(unopened_row).With(Tooltip(StringVariant(std::move(tip))));
      }

      tree_rows.Add(
          Row{std::move(unopened_row)}
              .With(CornerRadius{5.0F}, Border{drop_border, 2.0F},
                    DropTarget::Accepts<ConnectionDragPayload>(
                        [entry_key](const ConnectionDragPayload& payload) {
                          return payload.key != entry_key;
                        }))
              .On<DropEvents<ConnectionDragPayload>::Entered>(
                  [drop_hover_key, entry_key](const ConnectionDragPayload&, const DropEvent&) {
                    drop_hover_key = entry_key;
                  })
              .On<DropEvents<ConnectionDragPayload>::Exited>(
                  [drop_hover_key, entry_key](const ConnectionDragPayload&, const DropEvent&) {
                    if (drop_hover_key.Get() == entry_key) {
                      drop_hover_key = std::string{};
                    }
                  })
              .On<DropEvents<ConnectionDragPayload>::Dropped>(
                  [drop_hover_key, reorder_connections, entry_key](
                      const ConnectionDragPayload& payload, const DropEvent&) {
                    drop_hover_key = std::string{};
                    reorder_connections(payload.key, entry_key);
                  })
              .Key("conn-" + entry_key));
      continue;
    }

    const DbSession& session = *entry.session;
    const std::uint64_t session_id = session.id;
    const bool is_active = session_id == model.active_session;
    const bool is_expanded =
        std::ranges::find(collapsed_session_ids, session_id) == collapsed_session_ids.end();
    const bool session_has_selected_child =
        (active_tab != nullptr && active_tab->kind == WorkspaceTabKind::Table &&
         active_tab->session_id == session_id) ||
        (is_active && !model.active_database.empty());
    const bool highlight_session =
        is_active && (!is_expanded || !session_has_selected_child);
    const bool active_parent_hint = is_expanded && session_has_selected_child;

    const auto toggle_session_expand = [session_id, is_expanded, collapsed_sessions] {
      collapsed_sessions.Update([session_id, is_expanded](std::vector<std::uint64_t>& ids) {
        if (is_expanded) {
          if (std::ranges::find(ids, session_id) == ids.end()) {
            ids.push_back(session_id);
          }
        } else {
          std::erase(ids, session_id);
        }
      });
    };
    const auto click_session = [app, session_id, is_expanded, is_active, collapsed_sessions,
                                toggle_session_expand] {
      if (!is_active) {
        SelectSession(app, session_id);
        if (!is_expanded) {
          collapsed_sessions.Update(
              [session_id](std::vector<std::uint64_t>& ids) { std::erase(ids, session_id); });
        }
        return;
      }
      toggle_session_expand();
    };

    const auto refresh_session = [app, workspace, tasks, notify, session_id] {
      RefreshSessionObjects(app, workspace, tasks, session_id, notify, true);
    };

    const auto disconnect_session = [app, workspace, tasks, notify, session_id,
                                     collapsed_sessions, collapsed_groups, db_open_overrides,
                                     node_open_overrides] {
      collapsed_sessions.Update([session_id](std::vector<std::uint64_t>& ids) {
        std::erase(ids, session_id);
      });
      const std::string group_prefix = std::to_string(session_id) + ":";
      collapsed_groups.Update([&group_prefix](std::vector<std::string>& keys) {
        std::erase_if(keys, [&group_prefix](const std::string& key) {
          return key.starts_with(group_prefix);
        });
      });
      db_open_overrides.Update([&group_prefix](std::unordered_map<std::string, bool>& overrides) {
        std::erase_if(overrides, [&group_prefix](const auto& kv) {
          return kv.first.starts_with(group_prefix);
        });
      });
      node_open_overrides.Update([&group_prefix](std::unordered_map<std::string, bool>& overrides) {
        std::erase_if(overrides, [&group_prefix](const auto& kv) {
          return kv.first.starts_with(group_prefix);
        });
      });
      CloseSession(app, workspace, tasks, session_id, notify);
    };

    View close = TintedIcon(app::images::close, spec.colors.on_surface_variant, 11.0F)
                     .With(Padding{EdgeInsets::Symmetric(4.0F, 4.0F)}, CornerRadius{4.0F})
                     .OnClick(disconnect_session);

    View connection_row =
        TreeRow(
            TreeRowOptions{
                .prefix = {},
                .label = session.name,
                .trailing_text = std::to_string(session.objects.size()),
                .indent_level = 0,
                .selected = highlight_session,
                .emphasize = true,
                .active_hint = active_parent_hint,
                .muted = false,
                .prefix_color = std::nullopt,
                .status_dot = semantic.status_connected,
                .leading_icon = DatabaseIcon(
                    DetectDatabaseBrand(session.driver_path, session.uri, session.dialect), 15.0F),
                .expanded = is_expanded,
                .trailing_action = std::move(close),
                .on_toggle_expand = toggle_session_expand,
                .badge = make_conn_badge(session.production_mode, session.read_only),
            },
            click_session)
            .With(Grow(1.0F),
                  DragSource(ConnectionDragPayload{entry_key, session.name},
                             make_drag_preview(session.name),
                             DragGesture{.minimum_distance = 6.0F}))
            .On<DragSourceEvents::Ended>(
                [drop_hover_key](const DragDropResult&) { drop_hover_key = std::string{}; })
            .On<DragSourceEvents::Canceled>(
                [drop_hover_key](const DragEvent&) { drop_hover_key = std::string{}; });
    if (!session.remark.empty()) {
      connection_row =
          std::move(connection_row).With(Tooltip(StringVariant(session.remark)));
    }

    const ConnectionProfile edit_initial = entry.profile.value_or(ConnectionProfile{
        .name = session.name,
        .driver_path = session.driver_path,
        .uri = session.uri,
        .username = {},
        .password = {},
        .remark = session.remark,
        .read_only = session.read_only,
        .production_mode = session.production_mode,
        .show_system_databases = session.show_system_databases,
    });
    const std::optional<ConnectionProfile> edit_original = entry.profile;
    const auto open_edit_session_dialog = [dialogs, edit_original, edit_initial, session_id, app,
                                           workspace, profiles, profiles_path, tasks, notify,
                                           theme_config, language_mode, system_dark] {
      dialogs.Show([edit_original, edit_initial, session_id, app, workspace, profiles,
                    profiles_path, tasks, notify, theme_config, language_mode,
                    system_dark](DialogContext dialog) {
        return WithDialogTheme(
            theme_config, language_mode, system_dark,
            EditConnectionProfileDialog(dialog, edit_original, edit_initial, session_id, app,
                                        workspace, profiles, profiles_path, tasks, notify));
      });
    };

    tree_rows.Add(
        Row{std::move(connection_row)}
            .With(CornerRadius{5.0F}, Border{drop_border, 2.0F},
                  DropTarget::Accepts<ConnectionDragPayload>(
                      [entry_key](const ConnectionDragPayload& payload) {
                        return payload.key != entry_key;
                      }))
            .On<DropEvents<ConnectionDragPayload>::Entered>(
                [drop_hover_key, entry_key](const ConnectionDragPayload&, const DropEvent&) {
                  drop_hover_key = entry_key;
                })
            .On<DropEvents<ConnectionDragPayload>::Exited>(
                [drop_hover_key, entry_key](const ConnectionDragPayload&, const DropEvent&) {
                  if (drop_hover_key.Get() == entry_key) {
                    drop_hover_key = std::string{};
                  }
                })
            .On<DropEvents<ConnectionDragPayload>::Dropped>(
                [drop_hover_key, reorder_connections, entry_key](
                    const ConnectionDragPayload& payload, const DropEvent&) {
                  drop_hover_key = std::string{};
                  reorder_connections(payload.key, entry_key);
                })
            .On<ViewEvents::ContextMenuRequested>(
                [menu, loc, picker, adbc = session.session, refresh_session, app, workspace,
                 dialogs, tasks, copy_text, open_edit_session_dialog, disconnect_session,
                 session_id, uri = session.uri, session_name = session.name,
                 read_only = session.read_only, is_production = session.production_mode,
                 is_redis = (session.dialect == Dialect::Redis), notify, theme_config,
                 language_mode, system_dark, danger = semantic.status_failed](Point position) {
                  std::vector<MenuEntry> entries;
                  entries.emplace_back(MenuItem(
                      app::images::refresh,
                      loc.Get(is_redis ? app::strings::sidebar_ctx_refresh_dbs
                                       : app::strings::sidebar_ctx_refresh_objects),
                      refresh_session));
                  entries.emplace_back(MenuItem(
                      app::images::sql_console,
                      loc.Get(is_redis ? app::strings::sidebar_ctx_new_console
                                       : app::strings::nav_new_query),
                      [app, workspace, session_id] {
                        (void)OpenSqlTab(app, workspace, session_id);
                      }));
                  entries.emplace_back(MenuSection{});
                  entries.emplace_back(MenuItem(app::images::edit,
                                                loc.Get(app::strings::sidebar_ctx_edit_conn),
                                                open_edit_session_dialog));
                  entries.emplace_back(MenuItem(
                      app::images::copy, loc.Get(app::strings::sidebar_ctx_copy_uri),
                      [copy_text, uri] {
                        copy_text(uri, app::strings::sidebar_copy_uri_label);
                      }));
                  if (!is_redis) {
                    AppendDatabaseIoMenuEntries(entries, picker, adbc, {}, session_name, read_only,
                                                is_production, session_name, dialogs, tasks, notify,
                                                loc, refresh_session, theme_config, language_mode,
                                                system_dark);
                  }
                  entries.emplace_back(MenuSection{});
                  entries.emplace_back(
                      MenuItem(app::images::disconnect,
                               loc.Get(app::strings::sidebar_ctx_disconnect),
                               [disconnect_session, session_name, notify, loc] {
                                 disconnect_session();
                                 if (notify) {
                                   notify(loc.Fmt(app::strings::toast_disconnected, session_name));
                                 }
                               })
                          .IconTint(danger));
                  menu.ShowAt(position, std::move(entries));
                })
            .Key("conn-" + entry_key));

    if (!is_expanded) {
      continue;
    }

    const bool multi_schema = SessionHasMultipleSchemas(session);
    const bool use_db_hierarchy = SessionUsesDatabaseHierarchy(session);

    if (!use_db_hierarchy && session.objects.empty()) {
      tree_rows.Add(TreeRow(TreeRowOptions{
                                .prefix = {},
                                .label = UseString(session.dialect == Dialect::Redis
                                                       ? app::strings::sidebar_empty_redis
                                                       : app::strings::sidebar_empty_tables),
                                .trailing_text = {},
                                .indent_level = 1,
                                .selected = false,
                                .emphasize = false,
                                .active_hint = false,
                                .muted = true,
                            })
                        .Key("empty-" + std::to_string(session_id)));
      continue;
    }

    const auto render_object_row = [&](const DbObject& object, const std::string& key_prefix,
                                       std::size_t idx, int indent_level,
                                       bool hide_schema_prefix, Color icon_accent) {
      const bool is_redis = session.dialect == Dialect::Redis;
      const std::string object_schema =
          object.db_schema.empty() ? ObjectDatabaseName(session.dialect, object)
                                   : object.db_schema;
      const bool is_selected =
          active_tab != nullptr && active_tab->kind == WorkspaceTabKind::Table &&
          active_tab->session_id == session_id && active_tab->object_name == object.name &&
          active_tab->object_schema == object_schema &&
          active_tab->is_view == object.is_view;
      const std::string display_label =
          (!hide_schema_prefix && multi_schema && !object_schema.empty())
              ? (object_schema + "." + object.name)
              : object.name;
      const std::string name = object.name;
      const bool is_view = object.is_view;
      const std::string qualified =
          is_redis ? object.name : QualifiedName(session.dialect, object);
      const std::string open_in_sql = "SELECT * FROM " + qualified + ";";
      const std::string select_sql = "SELECT * FROM " + qualified + " LIMIT 100;";
      const std::string drop_sql = BuildDropObjectSql(session.dialect, object);
      const StringResource kind_res = ObjectKindResource(object);
      const std::string row_trailing =
          (is_redis && object.item_count.has_value())
              ? std::to_string(*object.item_count)
              : std::string{};
      std::string redis_db_index = "0";
      if (is_redis && object.name.size() > 2 &&
          (object.name.starts_with("db") || object.name.starts_with("DB"))) {
        redis_db_index = object.name.substr(2);
      }

      const auto open_object = [app, workspace, tasks, notify, session_id, name,
                                object_schema, is_view] {
        SelectObject(app, workspace, tasks, session_id, name, object_schema, is_view,
                     notify);
      };

      const auto open_schema_dialog = [dialogs, adbc = session.session, session_id, object,
                                       display_label, qualified, app, workspace, tasks,
                                       notify, theme_config, language_mode, system_dark] {
        if (!adbc || adbc->IsClosed()) {
          HandleSessionDisconnected(app, workspace, tasks, session_id, {}, notify);
          return;
        }
        dialogs.Show([adbc, session_id, object, display_label, qualified, app, workspace,
                      tasks, notify, theme_config, language_mode,
                      system_dark](DialogContext dialog) {
          return WithDialogTheme(
              theme_config, language_mode, system_dark,
              ObjectSchemaDialog(dialog, adbc, session_id, object, display_label, qualified,
                                 app, workspace, tasks, notify));
        });
      };

      const auto open_drop_dialog = [dialogs, adbc = session.session, session_id, object,
                                     display_label, drop_sql, app, workspace, tasks, notify,
                                     theme_config, language_mode, system_dark] {
        if (!adbc || adbc->IsClosed()) {
          HandleSessionDisconnected(app, workspace, tasks, session_id, {}, notify);
          return;
        }
        dialogs.Show([adbc, session_id, object, display_label, drop_sql, app, workspace,
                      tasks, notify, theme_config, language_mode,
                      system_dark](DialogContext dialog) {
          return WithDialogTheme(theme_config, language_mode, system_dark,
                                 DropObjectDialog(dialog, adbc, session_id, object,
                                                  display_label, drop_sql, app, workspace,
                                                  tasks, notify));
        });
      };

      const auto open_edit_table_dialog = [adbc = session.session, session_id, object,
                                           display_label, app, workspace, tasks, notify] {
        if (!adbc || adbc->IsClosed()) {
          HandleSessionDisconnected(app, workspace, tasks, session_id, {}, notify);
          return;
        }
        (void)OpenTableDesignTab(app, workspace, session_id, object, display_label);
      };

      const bool is_editable_table =
          !is_redis && !session.read_only && !object.is_view &&
          !ContainsIgnoreCaseAscii(object.table_type, "foreign");
      const bool obj_expandable =
          !is_redis && (!object.is_view || !object.columns.empty());
      const std::string obj_node_key = std::to_string(session_id) + ":obj:" + key_prefix + ":" +
                                       object_schema + ":" + name + ":" + std::to_string(idx);
      const auto obj_open_it = node_open_map.find(obj_node_key);
      const bool obj_open = obj_open_it != node_open_map.end() && obj_open_it->second;
      const auto toggle_obj_open = [node_open_overrides, obj_node_key, obj_open] {
        node_open_overrides.Update([&obj_node_key, obj_open](std::unordered_map<std::string, bool>& m) {
          m[obj_node_key] = !obj_open;
        });
      };
      const ImageResource& obj_icon =
          is_redis
              ? app::images::database
              : (ContainsIgnoreCaseAscii(object.table_type, "materialized")
                     ? app::images::mview
                     : (object.is_view
                            ? app::images::view
                            : (ContainsIgnoreCaseAscii(object.table_type, "foreign")
                                   ? app::images::foreign_table
                                   : app::images::table)));
      const Color resolved_icon_color = icon_accent;

      tree_rows.Add(
          TreeRow(TreeRowOptions{
                      .prefix = {},
                      .label = display_label,
                      .trailing_text = row_trailing,
                      .indent_level = indent_level,
                      .selected = is_selected,
                      .emphasize = is_redis && is_selected,
                      .active_hint = false,
                      .muted = false,
                      .prefix_color = icon_accent,
                      .status_dot = std::nullopt,
                      .leading_icon = TintedIcon(obj_icon, resolved_icon_color, 14.0F),
                      .expanded = obj_expandable ? std::optional<bool>(obj_open) : std::nullopt,
                      .on_toggle_expand =
                          obj_expandable ? toggle_obj_open : std::function<void()>{},
                  },
                  open_object)
              .On<ViewEvents::ContextMenuRequested>(
                  [menu, loc, picker, adbc = session.session, object, open_object, app, workspace,
                   dialogs, tasks, notify, theme_config, language_mode, system_dark,
                   open_schema_dialog, open_edit_table_dialog, copy_text, refresh_session,
                   open_drop_dialog, session_id, open_in_sql, select_sql, display_label,
                   object_schema, kind_res,
                   is_redis, session_ro = session.read_only,
                   is_production = session.production_mode, session_name = session.name,
                   is_editable_table, redis_db_index, obj_icon, resolved_icon_color,
                   danger = semantic.status_failed](Point position) {
                    if (is_redis) {
                      menu.ShowAt(position, {
                          MenuItem(app::images::database,
                                   loc.Get(app::strings::sidebar_ctx_open_browse), open_object)
                              .IconTint(resolved_icon_color),
                          MenuItem(app::images::sql_console,
                                   loc.Get(app::strings::sidebar_ctx_open_in_console),
                                   [app, workspace, session_id, redis_db_index,
                                    display_label] {
                                     (void)OpenSqlTab(app, workspace, session_id,
                                                      "SELECT " + redis_db_index,
                                                      "Redis · " + display_label,
                                                      "db" + redis_db_index);
                                   }),
                          MenuItem(app::images::info,
                                   loc.Get(app::strings::sidebar_ctx_view_fields),
                                   open_schema_dialog),
                          MenuSection{},
                          MenuItem(app::images::copy, loc.Get(app::strings::sidebar_ctx_copy_name),
                                   [copy_text, display_label] {
                                     copy_text(display_label,
                                               app::strings::sidebar_copy_name_label);
                                   }),
                          MenuSection{},
                          MenuItem(app::images::refresh,
                                   loc.Get(app::strings::sidebar_ctx_refresh_dbs), refresh_session),
                      });
                      return;
                    }
                    std::vector<MenuEntry> entries;
                    entries.emplace_back(
                        MenuItem(obj_icon, loc.Get(app::strings::sidebar_ctx_open_browse),
                                 open_object)
                            .IconTint(resolved_icon_color));
                    entries.emplace_back(MenuItem(
                        app::images::sql_console, loc.Get(app::strings::sidebar_ctx_open_in_sql),
                        [app, workspace, session_id, open_in_sql, display_label, object_schema] {
                          (void)OpenSqlTab(app, workspace, session_id, open_in_sql,
                                           "SQL · " + display_label, object_schema);
                        }));
                    entries.emplace_back(MenuItem(
                        app::images::info, loc.Get(app::strings::sidebar_ctx_view_schema),
                        open_schema_dialog));
                    if (is_editable_table) {
                      entries.emplace_back(MenuItem(
                          app::images::edit, loc.Get(app::strings::sidebar_ctx_edit_table),
                          open_edit_table_dialog));
                    }
                    entries.emplace_back(MenuSection{});
                    entries.emplace_back(MenuItem(
                        app::images::copy, loc.Get(app::strings::sidebar_ctx_copy_name),
                        [copy_text, display_label] {
                          copy_text(display_label, app::strings::sidebar_copy_name_label);
                        }));
                    entries.emplace_back(MenuItem(
                        app::images::copy, loc.Get(app::strings::sidebar_ctx_copy_select),
                        [copy_text, select_sql] {
                          copy_text(select_sql, app::strings::sidebar_copy_select_label);
                        }));
                    AppendTableIoMenuEntries(entries, picker, adbc, object, display_label,
                                             session_ro, is_production, session_name, dialogs,
                                             tasks, notify, loc, refresh_session, theme_config,
                                             language_mode, system_dark);
                    entries.emplace_back(MenuSection{});
                    entries.emplace_back(MenuItem(
                        app::images::refresh, loc.Get(app::strings::sidebar_ctx_refresh_objects),
                        refresh_session));
                    if (!session_ro) {
                      entries.emplace_back(
                          MenuItem(app::images::trash,
                                   loc.Fmt(app::strings::sidebar_ctx_drop_object, loc.Get(kind_res)),
                                   open_drop_dialog)
                              .IconTint(danger));
                    }
                    menu.ShowAt(position, std::move(entries));
                  })
              .Key("obj-" + key_prefix + "-" + object_schema + "-" + name + "-" +
                   std::to_string(idx)));

      if (obj_expandable && obj_open) {
        AppendTableSubtreeRows(tree_rows, session, object, obj_node_key, indent_level + 1,
                               node_open_overrides, app, workspace, menu, clipboard, notify, loc,
                               spec, semantic, copy_text);
      }
    };

    const auto render_object_group =
        [&](const SidebarObjectGroup& group, const std::string& group_id, int group_indent,
            bool hide_schema_prefix, std::string db_name = {}) {
          const bool group_open =
              std::ranges::find(collapsed_group_keys, group_id) == collapsed_group_keys.end();

          const auto toggle_group = [app, session_id, db_name, collapsed_groups, group_id] {
            if (!db_name.empty()) {
              SelectSessionDatabase(app, session_id, db_name);
            }
            collapsed_groups.Update([&group_id](std::vector<std::string>& keys) {
              const auto it = std::ranges::find(keys, group_id);
              if (it == keys.end()) {
                keys.push_back(group_id);
              } else {
                keys.erase(it);
              }
            });
          };

          const bool is_view_group = group.key == "views" || group.key == "mviews";
          const bool is_foreign_group = group.key == "foreign";
          const Color group_accent =
              is_view_group ? semantic.accent_view
                            : (is_foreign_group ? semantic.accent_external : semantic.accent_table);
          const ImageResource& group_icon = ObjectGroupIconResource(group.key);

          tree_rows.Add(
              TreeRow(TreeRowOptions{
                          .prefix = {},
                          .label = UseString(group.label),
                          .trailing_text = std::to_string(group.items.size()),
                          .indent_level = group_indent,
                          .selected = false,
                          .emphasize = true,
                          .active_hint = false,
                          .muted = false,
                          .prefix_color = group_accent,
                          .status_dot = std::nullopt,
                          .leading_icon = TintedIcon(group_icon, group_accent, 14.0F),
                          .expanded = group_open,
                      },
                      toggle_group)
                  .On<ViewEvents::ContextMenuRequested>(
                      [menu, loc, refresh_session, app, workspace, session_id,
                       db_name](Point position) {
                        menu.ShowAt(position, {
                            MenuItem(app::images::refresh,
                                     loc.Get(app::strings::sidebar_ctx_refresh_objects),
                                     refresh_session),
                            MenuItem(app::images::sql_console,
                                     loc.Get(app::strings::nav_new_query),
                                     [app, workspace, session_id, db_name] {
                                       (void)OpenSqlTab(app, workspace, session_id, {}, {},
                                                        db_name);
                                     }),
                        });
                      })
                  .Key("group-" + group_id));

          if (!group_open) {
            return;
          }

          if (group.items.empty()) {
            tree_rows.Add(TreeRow(TreeRowOptions{
                                      .prefix = {},
                                      .label = loc.Get(app::strings::sidebar_empty_items),
                                      .trailing_text = {},
                                      .indent_level = group_indent + 1,
                                      .selected = false,
                                      .emphasize = false,
                                      .active_hint = false,
                                      .muted = true,
                                  })
                              .Key("group-empty-" + group_id));
            return;
          }

          for (std::size_t idx = 0; idx < group.items.size(); ++idx) {
            render_object_row(*group.items[idx], group_id, idx, group_indent + 1,
                              hide_schema_prefix, group_accent);
          }
        };

    if (session.dialect == Dialect::Redis) {
      const std::string key_prefix = std::to_string(session_id) + ":redis";
      for (std::size_t idx = 0; idx < session.objects.size(); ++idx) {
        render_object_row(session.objects[idx], key_prefix, idx, 1, true,
                          semantic.accent_database);
      }
    } else if (use_db_hierarchy) {
      const std::vector<SidebarDatabaseGroup> db_buckets = GroupSessionDatabases(session);
      for (const SidebarDatabaseGroup& db_bucket : db_buckets) {
        const std::string db_key = std::to_string(session_id) + ":db:" + db_bucket.name;
        const auto override_it = db_open_map.find(db_key);
        const bool db_open =
            override_it != db_open_map.end() ? override_it->second : db_bucket.default_open;
        const bool is_db_selected =
            is_active && model.active_database.size() == db_bucket.name.size() &&
            ContainsIgnoreCaseAscii(model.active_database, db_bucket.name);
        const bool db_has_selected_table =
            DatabaseBucketHasSelectedTable(session, db_bucket, active_tab);
        const auto toggle_db = [app, session_id, db_name = db_bucket.name, db_open_overrides,
                                db_key, db_open] {
          SelectSessionDatabase(app, session_id, db_name);
          db_open_overrides.Update([&db_key, db_open](std::unordered_map<std::string, bool>& map) {
            map[db_key] = !db_open;
          });
        };
        const auto click_db = [app, session_id, db_name = db_bucket.name, is_db_selected,
                               db_open_overrides, db_key, db_open] {
          if (!is_db_selected) {
            SelectSessionDatabase(app, session_id, db_name);
            if (!db_open) {
              db_open_overrides.Update([&db_key](std::unordered_map<std::string, bool>& map) {
                map[db_key] = true;
              });
            }
            return;
          }
          db_open_overrides.Update([&db_key, db_open](std::unordered_map<std::string, bool>& map) {
            map[db_key] = !db_open;
          });
        };

        const Color db_icon_color = (!db_open && db_bucket.is_system)
                                        ? WithAlpha(semantic.accent_database, 0.55F)
                                        : semantic.accent_database;
        tree_rows.Add(
            TreeRow(TreeRowOptions{
                        .prefix = {},
                        .label = db_bucket.name,
                        .trailing_text = std::to_string(db_bucket.object_count),
                        .indent_level = 1,
                        .selected = is_db_selected && !db_has_selected_table,
                        .emphasize = db_open,
                        .active_hint = is_db_selected && db_has_selected_table,
                        .muted = !db_open && db_bucket.is_system,
                        .prefix_color = std::optional<Color>(db_icon_color),
                        .status_dot = std::nullopt,
                        .leading_icon = TintedIcon(app::images::database, db_icon_color, 14.0F),
                        .expanded = db_open,
                        .on_toggle_expand = toggle_db,
                    },
                    click_db)
                .On<ViewEvents::ContextMenuRequested>(
                    [menu, loc, picker, adbc = session.session, db_name = db_bucket.name,
                     read_only = session.read_only, is_production = session.production_mode,
                     session_name = session.name, dialogs, tasks, notify, theme_config,
                     language_mode, system_dark, refresh_session, app, workspace,
                     session_id](Point position) {
                      std::vector<MenuEntry> entries;
                      entries.emplace_back(MenuItem(
                          app::images::refresh,
                          loc.Get(app::strings::sidebar_ctx_refresh_objects), refresh_session));
                      entries.emplace_back(MenuItem(
                          app::images::sql_console, loc.Get(app::strings::nav_new_query),
                          [app, workspace, session_id, db_name] {
                            (void)OpenSqlTab(app, workspace, session_id, {}, {}, db_name);
                          }));
                      AppendDatabaseIoMenuEntries(entries, picker, adbc, db_name, db_name,
                                                  read_only, is_production, session_name, dialogs,
                                                  tasks, notify, loc, refresh_session, theme_config,
                                                  language_mode, system_dark);
                      menu.ShowAt(position, std::move(entries));
                    })
                .Key("db-" + db_key));

        if (!db_open) {
          continue;
        }
        for (const SidebarObjectGroup& group : db_bucket.groups) {
          render_object_group(group, db_key + ":" + group.key, 2, true, db_bucket.name);
        }
        AppendDatabaseExtraGroups(tree_rows, session, db_bucket, db_key, 2, node_open_overrides,
                                  app, workspace, saved_queries, profiles_path, config_db, menu,
                                  dialogs, clipboard, notify, loc, spec, semantic, theme_config,
                                  language_mode, system_dark, copy_text);
      }
    } else {
      const std::vector<SidebarObjectGroup> groups = GroupSessionObjects(session);
      for (const SidebarObjectGroup& group : groups) {
        render_object_group(group, std::to_string(session_id) + ":" + group.key, 1, false);
      }
    }
  }

  TextField search_field =
      TextField(conn_search)
          .Placeholder(app::strings::sidebar_search_placeholder)
          .Variant(TextFieldVariant::Outlined)
          .LineLimits(TextFieldLineLimits::SingleLine())
          .VerticalAlign(TextVerticalAlign::Center)
          .LeadingIcon(app::images::search)
          .OnChanged([conn_search](const TextEditingValue& value) { conn_search = value; });
  if (!conn_query.empty()) {
    search_field =
        std::move(search_field)
            .TrailingIcon(app::images::close, app::strings::action_clear)
            .OnTrailingIconClick([conn_search] { conn_search = TextEditingValue{}; });
  }

  View tree_view;
  if (tree_rows.Size() == 0) {
    const std::string empty_msg =
        conn_query.empty() ? UseString(app::strings::sidebar_empty)
                           : UseString(app::strings::sidebar_search_no_match, conn_query);
    tree_view = MutedText(empty_msg).With(Grow(1.0F));
  } else {
    tree_view = ScrollView(Column{std::move(tree_rows)}
                               .With(Spacing{1.0F}, CrossAlign{CrossAxisAlignment::Stretch}))
                    .With(Grow(1.0F));
  }

  return Column{
      CompactTextField(std::move(search_field), 28.0F, 8.0F, font_size::kChip),
      std::move(tree_view),
  }.With(Padding{EdgeInsets::Symmetric(6.0F, 6.0F)}, Spacing{5.0F},
         CrossAlign{CrossAxisAlignment::Stretch},
         Background{VisualFill{spec.colors.surface_container_low}});
}

} // namespace dbpp
