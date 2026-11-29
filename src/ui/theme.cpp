#include <huxerui/huxerui.h>
#include "app_resources.h"

import dbpp.settings;
import dbpp.types;
import dbpp.adbc;

#include "ui/theme_palette.h"
#include "ui/theme.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace dbpp::ui {

using namespace huxerui;

namespace {

struct InteractionSink {
  class Extension;
  State<InteractionState> target;
};

class InteractionSink::Extension final : public NodeExtension {
public:
  Extension(ViewNode&, const InteractionSink& spec) : target_(spec.target) {}

  void Update(ViewNode&, const InteractionSink& spec) {
    target_ = spec.target;
  }

  void OnInteraction(ViewNode&, const InteractionState& state,
                     const std::optional<InteractionEvent>&) override {
    target_ = state;
  }

private:
  State<InteractionState> target_;
};

} // namespace

View AccentDot(Color color, float size) {
  return Spacer().With(
      Grow(0.0F),
      Frame{.width = size, .height = size, .min_width = size, .max_width = size,
            .min_height = size, .max_height = size},
      CornerRadius{size * 0.5F}, Background{VisualFill{color}});
}

namespace {

const huxerui::ImageResource& BrandImageResource(dbpp::DatabaseBrand brand) {
  switch (brand) {
    case dbpp::DatabaseBrand::Sqlite: return app::images::db_sqlite;
    case dbpp::DatabaseBrand::Postgresql: return app::images::db_postgresql;
    case dbpp::DatabaseBrand::Mysql: return app::images::db_mysql;
    case dbpp::DatabaseBrand::Mariadb: return app::images::db_mariadb;
    case dbpp::DatabaseBrand::Duckdb: return app::images::db_duckdb;
    case dbpp::DatabaseBrand::Redis: return app::images::db_redis;
    case dbpp::DatabaseBrand::Mssql: return app::images::db_mssql;
    case dbpp::DatabaseBrand::Clickhouse: return app::images::db_clickhouse;
    case dbpp::DatabaseBrand::FlightSql: return app::images::db_flightsql;
    case dbpp::DatabaseBrand::Snowflake: return app::images::db_snowflake;
    case dbpp::DatabaseBrand::BigQuery: return app::images::db_bigquery;
    case dbpp::DatabaseBrand::Trino: return app::images::db_trino;
    case dbpp::DatabaseBrand::Databricks: return app::images::db_databricks;
    case dbpp::DatabaseBrand::Redshift: return app::images::db_redshift;
    case dbpp::DatabaseBrand::Custom:
    default:
      return app::images::db_custom;
  }
}

} // namespace

View TintedIcon(const ImageResource& resource, Color color, float size) {
  return Image(resource)
      .Fit(ImageFit::Contain)
      .Tint(color)
      .With(Grow(0.0F),
            Frame{.width = size, .height = size, .min_width = size, .max_width = size,
                  .min_height = size, .max_height = size});
}

View DatabaseIcon(dbpp::DatabaseBrand brand, float size) {
  return Image(BrandImageResource(brand))
      .Fit(ImageFit::Contain)
      .With(Grow(0.0F),
            Frame{.width = size, .height = size, .min_width = size, .max_width = size,
                  .min_height = size, .max_height = size});
}

[[huxerui::composable]] View DatabaseBadgeIcon(dbpp::DatabaseBrand brand, float icon_size,
                                               float tile_size) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  return Column{DatabaseIcon(brand, icon_size)}
      .With(Grow(0.0F),
            Frame{.width = tile_size, .height = tile_size, .min_width = tile_size,
                  .max_width = tile_size, .min_height = tile_size, .max_height = tile_size},
            MainAlign{MainAxisAlignment::Center}, CrossAlign{CrossAxisAlignment::Center},
            CornerRadius{8.0F}, Background{VisualFill{spec.colors.surface_container_low}},
            Border{semantic.border_subtle, 1.0F});
}

View StatusBadge(std::string text, Color foreground, Color background, Color border) {
  return Text(std::move(text))
      .Style(TextStyle{Font::System(font_size::kCaption).WithWeight(FontWeight::Medium), foreground})
      .LineLimit(1)
      .With(Padding{EdgeInsets::Symmetric(7.0F, 2.0F)}, CornerRadius{10.0F},
            Background{VisualFill{background}}, Border{border, 1.0F});
}

namespace {

huxerui::Color ConfigureActionButtonStyle(ButtonStyle& style, ButtonTone tone,
                                          const ThemeSpec& spec,
                                          const SemanticColors& semantic, float font_size_px) {
  huxerui::Color border_color = semantic.border_subtle;
  switch (tone) {
    case ButtonTone::Primary: {
      const bool light_ink = semantic.on_primary_button.red > 0.5F;
      const Color hover = light_ink ? Color::Rgb(255, 255, 255, 0.14F)
                                    : Color::Rgb(0, 0, 0, 0.08F);
      const Color press = light_ink ? Color::Rgb(255, 255, 255, 0.22F)
                                    : Color::Rgb(0, 0, 0, 0.14F);
      style.background = semantic.primary_button_fill;
      style.label_style =
          TextStyle{Font::System(font_size_px).WithWeight(FontWeight::Medium),
                    semantic.on_primary_button};
      style.indication = TintedIndication(hover, press, spec.colors.primary);
      border_color = Color::Transparent();
      break;
    }
    case ButtonTone::Danger:
      style.background = VisualFill{semantic.danger_container};
      style.label_style =
          TextStyle{Font::System(font_size_px).WithWeight(FontWeight::Medium), semantic.danger};
      style.indication = TintedIndication(WithAlpha(semantic.danger, 0.12F),
                                          WithAlpha(semantic.danger, 0.20F), semantic.danger);
      border_color = WithAlpha(semantic.danger, 0.45F);
      break;
    case ButtonTone::DangerSolid:
      style.background = VisualFill{semantic.danger_solid};
      style.label_style =
          TextStyle{Font::System(font_size_px).WithWeight(FontWeight::SemiBold),
                    semantic.on_danger};
      style.indication = TintedIndication(Color::Rgb(255, 255, 255, 0.14F),
                                          Color::Rgb(255, 255, 255, 0.22F), semantic.danger_solid);
      border_color = Color::Transparent();
      break;
    case ButtonTone::Subtle:
      style.background = VisualFill{Color::Transparent()};
      style.label_style =
          TextStyle{Font::System(font_size_px), spec.colors.on_surface_variant};
      style.indication =
          TintedIndication(semantic.hover_fill, semantic.press_fill, spec.colors.primary);
      border_color = Color::Transparent();
      break;
    case ButtonTone::Default:
    default:
      style.background = VisualFill{spec.colors.surface};
      style.label_style = TextStyle{Font::System(font_size_px), spec.colors.on_surface};
      style.indication =
          TintedIndication(semantic.hover_fill, semantic.press_fill, spec.colors.primary);
      border_color = semantic.border_subtle;
      break;
  }
  return border_color;
}

} // namespace

[[huxerui::composable]] View ActionButton(View action, ButtonTone tone) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  ButtonStyle style = UseEnvironment<ButtonStyle>();
  style.corner_radii = CornerRadii{6.0F};
  const Color border_color =
      ConfigureActionButtonStyle(style, tone, spec, semantic, font_size::kBody);

  ThemeDefinition definition = OverrideButtonStyle(std::move(style));
  View button = action;
  button = std::move(button).With(Border{border_color, 1.0F}, CornerRadius{6.0F});
  return Theme(std::move(definition), std::move(button));
}

[[huxerui::composable]] View CompactActionButton(View action, ButtonTone tone, float height,
                                                 float horizontal_padding) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  ButtonStyle style = UseEnvironment<ButtonStyle>();
  style.corner_radii = CornerRadii{6.0F};
  style.minimum_height = height;
  style.padding = EdgeInsets::Symmetric(horizontal_padding, 0.0F);
  const Color border_color =
      ConfigureActionButtonStyle(style, tone, spec, semantic, font_size::kChip);

  ThemeDefinition definition = OverrideButtonStyle(std::move(style));
  View button = action;
  button = std::move(button).With(
      Frame{.height = height, .min_height = height, .max_height = height},
      Border{border_color, 1.0F}, CornerRadius{6.0F});
  return Theme(std::move(definition), std::move(button));
}

[[huxerui::composable]] View CompactIconButton(
    const ImageResource& icon, std::function<void()> on_click, bool enabled,
    StringVariant tooltip, ButtonTone tone, float size, float icon_size,
    std::optional<Color> icon_tint) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  auto interaction = UseState(InteractionState{});
  const InteractionState state = interaction.Get();
  const bool hovered = enabled && (state.hovered || state.focus_visible);
  const bool pressed = enabled && state.pressed;

  VisualFill bg{Color::Transparent()};
  Color border_color = Color::Transparent();
  Color resolved_tint = icon_tint.value_or(spec.colors.on_surface);

  if (tone == ButtonTone::Primary) {
    if (enabled) {
      bg = semantic.primary_button_fill;
      resolved_tint = icon_tint.value_or(semantic.on_primary_button);
    } else {
      bg = VisualFill{spec.colors.surface_container_low};
      border_color = semantic.border_subtle;
      resolved_tint = WithAlpha(spec.colors.on_surface_variant, 0.45F);
    }
  } else if (tone == ButtonTone::Subtle) {
    bg = pressed ? VisualFill{semantic.press_fill}
                 : (hovered ? VisualFill{semantic.hover_fill} : VisualFill{Color::Transparent()});
    if (!enabled) {
      resolved_tint = WithAlpha(spec.colors.on_surface_variant, 0.45F);
    }
  } else {
    bg = pressed ? VisualFill{semantic.press_fill}
                 : (hovered ? VisualFill{semantic.hover_fill} : VisualFill{spec.colors.surface});
    border_color = hovered ? semantic.border_strong : semantic.border_subtle;
    if (!enabled) {
      bg = VisualFill{spec.colors.surface_container_low};
      resolved_tint = WithAlpha(spec.colors.on_surface_variant, 0.45F);
    }
  }

  View btn =
      Row{TintedIcon(icon, resolved_tint, icon_size)}
          .With(Grow(0.0F),
                Frame{.width = size, .height = size, .min_width = size, .max_width = size,
                      .min_height = size, .max_height = size},
                MainAlign{MainAxisAlignment::Center}, CrossAlign{CrossAxisAlignment::Center},
                CornerRadius{6.0F}, Background{std::move(bg)}, Border{border_color, 1.0F},
                InteractionSink{interaction}, Enabled{enabled}, Tooltip(std::move(tooltip)));
  if (tone == ButtonTone::Primary && enabled && (pressed || hovered)) {
    btn = std::move(btn).With(Opacity{pressed ? 0.80F : 0.90F});
  }
  return std::move(btn).OnClick([on_click = std::move(on_click), enabled] {
    if (enabled && on_click) {
      on_click();
    }
  });
}

[[huxerui::composable]] View CompactTextField(View field, float height, float horizontal_padding,
                                              float font_size_px) {
  TextFieldStyle style = UseEnvironment<TextFieldStyle>();
  style.show_label = false;
  style.outlined.minimum_height = height;
  style.outlined.corner_radii = CornerRadii{6.0F};
  style.text_style.font = Font::System(font_size_px);
  style.placeholder_style.font = Font::System(font_size_px);
  style.padding = EdgeInsets::Symmetric(horizontal_padding, 0.0F);
  ThemeDefinition definition = OverrideTextFieldStyle(std::move(style));
  View wrapped = field;
  wrapped = std::move(wrapped).With(
      Frame{.height = height, .min_height = height, .max_height = height});
  return Theme(std::move(definition), std::move(wrapped));
}

[[huxerui::composable]] View CompactPagerButton(std::string label, std::function<void()> on_click,
                                                bool enabled, float height,
                                                std::optional<StringVariant> tooltip) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  ButtonStyle style = UseEnvironment<ButtonStyle>();
  style.minimum_height = height;
  style.padding = EdgeInsets::Symmetric(6.0F, 0.0F);
  style.corner_radii = CornerRadii{5.0F};
  style.background = VisualFill{Color::Transparent()};
  style.label_style =
      TextStyle{Font::Monospace(font_size::kCaption).WithWeight(FontWeight::Medium),
                spec.colors.on_surface};
  style.indication =
      TintedIndication(semantic.hover_fill, semantic.press_fill, spec.colors.primary);

  ThemeDefinition definition = OverrideButtonStyle(std::move(style));
  View button = Button(label)
                    .OnClick(on_click)
                    .With(Enabled{enabled},
                          Frame{.height = height, .min_width = 24.0F, .min_height = height,
                                .max_height = height},
                          CornerRadius{5.0F});
  if (tooltip.has_value()) {
    button = std::move(button).With(Tooltip(*tooltip));
  }
  return Theme(std::move(definition), std::move(button));
}

[[huxerui::composable]] View TitleBarButton(std::string label, std::function<void()> on_click,
                                            bool active,
                                            const ImageResource* leading_icon) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  auto interaction = UseState(InteractionState{});
  if (leading_icon != nullptr) {
    const InteractionState state = interaction.Get();
    const bool hovered = state.enabled && (state.hovered || state.pressed || state.focus_visible);
    const Color fg = active ? spec.colors.on_primary_container : spec.colors.on_surface;
    const Color icon_color = active ? spec.colors.primary : spec.colors.on_surface_variant;
    const Color bg =
        active ? spec.colors.primary_container
               : (state.pressed ? semantic.press_fill
                                : (hovered ? semantic.hover_fill : Color::Transparent()));
    const Color border_color = active ? WithAlpha(spec.colors.primary, 0.50F) : Color::Transparent();
    const Font font = active ? Font::System(font_size::kChip).WithWeight(FontWeight::SemiBold)
                             : Font::System(font_size::kChip).WithWeight(FontWeight::Medium);
    return Row{
        TintedIcon(*leading_icon, icon_color, 14.0F),
        Text(std::move(label)).Style(TextStyle{font, fg}).LineLimit(1),
    }
        .With(Frame{.min_height = 26.0F}, Padding{EdgeInsets::Symmetric(10.0F, 4.0F)},
              Spacing{6.0F}, CrossAlign{CrossAxisAlignment::Center}, CornerRadius{6.0F},
              Background{VisualFill{bg}}, Border{border_color, 1.0F}, InteractionSink{interaction})
        .OnClick(std::move(on_click));
  }
  ButtonStyle style = UseEnvironment<ButtonStyle>();
  style.padding = EdgeInsets::Symmetric(10.0F, 4.0F);
  style.minimum_height = 26.0F;
  style.corner_radii = CornerRadii{6.0F};
  Color border_color = Color::Transparent();
  if (active) {
    style.background = VisualFill{spec.colors.primary_container};
    style.label_style =
        TextStyle{Font::System(font_size::kChip).WithWeight(FontWeight::SemiBold),
                  spec.colors.on_primary_container};
    style.indication =
        TintedIndication(semantic.hover_fill, semantic.press_fill, spec.colors.primary);
    border_color = WithAlpha(spec.colors.primary, 0.50F);
  } else {
    style.background = VisualFill{Color::Transparent()};
    style.label_style =
        TextStyle{Font::System(font_size::kChip).WithWeight(FontWeight::Medium),
                  spec.colors.on_surface};
    style.indication =
        TintedIndication(semantic.hover_fill, semantic.press_fill, spec.colors.primary);
  }
  ThemeDefinition definition = OverrideButtonStyle(std::move(style));
  View button = Button(std::move(label))
                    .OnClick(std::move(on_click))
                    .With(Border{border_color, 1.0F}, CornerRadius{6.0F});
  return Theme(std::move(definition), std::move(button));
}

[[huxerui::composable]] View NavItem(std::string label, std::string detail, bool selected,
                                     std::function<void()> on_click, View trailing,
                                     std::optional<Color> accent_dot, View leading) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  auto interaction = UseState(InteractionState{});
  const InteractionState state = interaction.Get();
  const bool hovered = state.enabled && (state.hovered || state.pressed || state.focus_visible);
  const Color foreground = selected ? spec.colors.on_primary_container : spec.colors.on_surface;
  const Color detail_color =
      selected ? WithAlpha(spec.colors.on_primary_container, 0.78F) : spec.colors.on_surface_variant;

  View label_view = Text(std::move(label))
                        .Style(TextStyle{Font::System(font_size::kBody).WithWeight(FontWeight::SemiBold),
                                         foreground});
  if (!detail.empty()) {
    label_view = Column{
        std::move(label_view),
        Text(std::move(detail)).Style(TextStyle{Font::System(font_size::kCaption), detail_color}),
    }.With(Spacing{2.0F}, CrossAlign{CrossAxisAlignment::Stretch});
  }

  Views row_items;
  if (leading) {
    row_items.Add(std::move(leading));
  } else if (accent_dot.has_value()) {
    row_items.Add(AccentDot(*accent_dot, 8.0F));
  }
  row_items.Add(std::move(label_view).With(Grow(1.0F)));
  if (trailing) {
    row_items.Add(std::move(trailing));
  }

  const Color bg_color =
      selected ? spec.colors.primary_container
               : (state.pressed ? semantic.press_fill
                                : (hovered ? semantic.hover_fill : Color::Transparent()));
  const Color border_color =
      selected ? WithAlpha(spec.colors.primary, 0.55F)
               : (hovered ? semantic.border_subtle : Color::Transparent());

  View row = Row{std::move(row_items)}
                 .With(Padding{EdgeInsets::Symmetric(10.0F, 8.0F)}, Spacing{8.0F},
                       CrossAlign{CrossAxisAlignment::Center}, CornerRadius{7.0F},
                       Background{VisualFill{bg_color}}, Border{border_color, 1.0F},
                       InteractionSink{interaction});

  if (on_click) {
    return std::move(row).OnClick(std::move(on_click));
  }
  return row;
}

[[huxerui::composable]] View TreeRow(TreeRowOptions options, std::function<void()> on_click) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  auto interaction = UseState(InteractionState{});
  const InteractionState state = interaction.Get();
  const bool hovered = state.enabled && (state.hovered || state.pressed || state.focus_visible);

  const Color foreground =
      options.selected
          ? spec.colors.on_primary_container
          : (options.muted ? spec.colors.on_surface_variant : spec.colors.on_surface);
  const Color secondary =
      options.selected
          ? WithAlpha(spec.colors.on_primary_container, 0.78F)
          : WithAlpha(spec.colors.on_surface_variant, options.muted ? 0.72F : 0.90F);
  const Color bg_color =
      options.selected
          ? spec.colors.primary_container
          : (state.pressed
                 ? semantic.press_fill
                 : (hovered ? semantic.hover_fill
                            : (options.active_hint ? WithAlpha(spec.colors.primary, 0.06F)
                                                   : Color::Transparent())));
  const Color border_color =
      options.selected
          ? WithAlpha(spec.colors.primary, 0.40F)
          : (hovered ? semantic.border_subtle
                     : (options.active_hint ? WithAlpha(spec.colors.primary, 0.28F)
                                            : Color::Transparent()));

  constexpr float kBaseLeftPadding = 6.0F;
  constexpr float kIndentStep = 14.0F;
  constexpr float kChevronSlot = 12.0F;
  const float left_padding =
      kBaseLeftPadding + static_cast<float>(std::max(0, options.indent_level)) * kIndentStep;
  const bool split_chevron_click =
      options.expanded.has_value() && static_cast<bool>(options.on_toggle_expand);

  View chevron_view;
  if (options.expanded.has_value()) {
    const Color p_color = options.selected
                              ? spec.colors.primary
                              : options.prefix_color.value_or(secondary);
    chevron_view =
        TintedIcon(*options.expanded ? app::images::chevron_down : app::images::chevron_right,
                   p_color, kChevronSlot);
    if (split_chevron_click) {
      chevron_view =
          Row{std::move(chevron_view)}
              .With(Padding{EdgeInsets{.top = 3.0F, .right = 2.0F, .bottom = 3.0F,
                                       .left = left_padding}},
                    CrossAlign{CrossAxisAlignment::Center})
              .OnClick(std::move(options.on_toggle_expand));
    }
  } else if (!options.prefix.empty()) {
    const Color p_color = options.selected
                              ? spec.colors.primary
                              : options.prefix_color.value_or(secondary);
    chevron_view = Text(options.prefix)
                       .Style(TextStyle{Font::System(font_size::kCaption), p_color})
                       .Align(TextAlign::Center)
                       .LineLimit(1)
                       .With(Frame{.width = kChevronSlot, .min_width = kChevronSlot,
                                   .max_width = kChevronSlot});
  } else {
    chevron_view = Spacer().With(
        Grow(0.0F),
        Frame{.width = kChevronSlot, .height = kChevronSlot, .min_width = kChevronSlot,
              .max_width = kChevronSlot, .min_height = kChevronSlot, .max_height = kChevronSlot});
  }

  Views main_children;
  if (!split_chevron_click) {
    main_children.Add(std::move(chevron_view));
  }
  const bool has_leading_icon = static_cast<bool>(options.leading_icon);
  if (options.leading_icon) {
    main_children.Add(options.leading_icon);
  } else if (options.status_dot.has_value()) {
    main_children.Add(AccentDot(*options.status_dot, 7.0F));
  }

  const float font_px =
      options.emphasize && options.indent_level > 0 ? font_size::kChip : 13.0F;
  const Font label_font = (options.emphasize || options.selected)
                              ? Font::System(font_px).WithWeight(FontWeight::SemiBold)
                              : Font::System(font_px);
  main_children.Add(Text(options.label)
                        .Style(TextStyle{label_font, foreground})
                        .LineLimit(1)
                        .Overflow(TextOverflow::Ellipsis)
                        .With(Grow(1.0F)));

  if (options.badge) {
    main_children.Add(std::move(options.badge));
  }

  if (has_leading_icon && options.status_dot.has_value()) {
    main_children.Add(AccentDot(*options.status_dot, 6.0F));
  }

  if (!options.trailing_text.empty()) {
    main_children.Add(Text(options.trailing_text)
                          .Style(TextStyle{Font::System(font_size::kCaption), secondary})
                          .LineLimit(1));
  }

  const bool has_trailing_action = static_cast<bool>(options.trailing_action);
  View main_area =
      Row{std::move(main_children)}
          .With(Grow(1.0F),
                Padding{EdgeInsets{.top = 3.0F,
                                   .right = has_trailing_action ? 2.0F : 6.0F,
                                   .bottom = 3.0F,
                                   .left = split_chevron_click ? 2.0F : left_padding}},
                Spacing{4.0F}, CrossAlign{CrossAxisAlignment::Center});
  if (on_click) {
    main_area = std::move(main_area).OnClick(std::move(on_click));
  }

  Views outer_children;
  if (split_chevron_click) {
    outer_children.Add(std::move(chevron_view));
  }
  outer_children.Add(std::move(main_area));
  if (has_trailing_action) {
    outer_children.Add(options.trailing_action);
  }

  return Row{std::move(outer_children)}.With(
      Frame{.min_height = 24.0F},
      Padding{EdgeInsets{.top = 0.0F,
                         .right = has_trailing_action ? 3.0F : 0.0F,
                         .bottom = 0.0F,
                         .left = 0.0F}},
      Spacing{0.0F}, CrossAlign{CrossAxisAlignment::Center}, CornerRadius{5.0F},
      Background{VisualFill{bg_color}}, Border{border_color, 1.0F},
      InteractionSink{interaction});
}

[[huxerui::composable]] View WorkspaceTabItem(WorkspaceTabItemOptions options,
                                              std::function<void()> on_select,
                                              std::function<void()> on_close) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  auto interaction = UseState(InteractionState{});
  const InteractionState state = interaction.Get();
  const bool hovered = state.enabled && (state.hovered || state.pressed || state.focus_visible);

  const Color foreground =
      options.active ? spec.colors.on_surface : spec.colors.on_surface_variant;
  const Color secondary =
      options.active ? spec.colors.on_surface_variant : WithAlpha(spec.colors.on_surface_variant, 0.78F);
  const Color bg_color =
      options.active
          ? spec.colors.surface
          : (state.pressed ? semantic.press_fill
                           : (hovered ? semantic.hover_fill : spec.colors.surface_container));
  const Color border_color =
      options.active ? semantic.border_strong
                     : (hovered ? semantic.border_subtle : Color::Transparent());

  const Font label_font =
      options.active ? Font::System(font_size::kChip).WithWeight(FontWeight::SemiBold)
                     : Font::System(font_size::kChip).WithWeight(FontWeight::Medium);

  Views label_parts;
  if (options.leading_icon) {
    label_parts.Add(std::move(options.leading_icon));
  } else if (options.kind_accent.has_value()) {
    label_parts.Add(AccentDot(*options.kind_accent, 6.0F));
  }
  if (options.dirty) {
    label_parts.Add(
        Text("●").Style(TextStyle{Font::System(font_size::kCaption), semantic.warning}));
  }
  label_parts.Add(Text(options.label)
                      .Style(TextStyle{label_font, foreground})
                      .LineLimit(1)
                      .Overflow(TextOverflow::Ellipsis));
  if (!options.sublabel.empty()) {
    label_parts.Add(Text(options.sublabel)
                        .Style(TextStyle{Font::System(font_size::kCaption), secondary})
                        .LineLimit(1)
                        .Overflow(TextOverflow::Ellipsis));
  }

  View label_area =
      Row{std::move(label_parts)}
          .With(Padding{EdgeInsets{.top = 4.0F, .right = 4.0F, .bottom = 4.0F, .left = 10.0F}},
                Spacing{5.0F}, CrossAlign{CrossAxisAlignment::Center})
          .OnClick(std::move(on_select));

  View close_area =
      Text("×")
          .Style(TextStyle{Font::System(13.0F), secondary})
          .With(Padding{EdgeInsets{.top = 4.0F, .right = 8.0F, .bottom = 4.0F, .left = 4.0F}},
                CornerRadius{4.0F})
          .OnClick(std::move(on_close));

  const VisualFill indicator_fill =
      options.active ? (options.is_sql ? VisualFill{semantic.accent_sql} : semantic.accent_gradient)
                     : VisualFill{Color::Transparent()};

  return Column{
      Row{std::move(label_area), std::move(close_area)}
          .With(Spacing{0.0F}, CrossAlign{CrossAxisAlignment::Center}),
      Spacer().With(Grow(0.0F), Frame{.height = 2.5F, .min_height = 2.5F, .max_height = 2.5F},
                    Background{indicator_fill}),
  }.With(Frame{.max_width = 240.0F, .min_height = 30.0F}, Spacing{0.0F},
         CrossAlign{CrossAxisAlignment::Stretch}, CornerRadius{6.0F}, ClipChildren{},
         Background{VisualFill{bg_color}}, Border{border_color, 1.0F},
         InteractionSink{interaction});
}

View PageTitle(std::string title, View actions) {
  return Row{
      Text(title, TextRole::Title),
      Spacer(),
      std::move(actions),
  }.With(CrossAlign{CrossAxisAlignment::Center}, Spacing{8.0F});
}

[[huxerui::composable]] View Caption(std::string text) {
  const ThemeSpec& spec = UseTheme();
  return Text(text).Style(
      TextStyle{Font::System(font_size::kCaption).WithWeight(FontWeight::Bold),
                spec.colors.on_surface_variant});
}

[[huxerui::composable]] View MutedText(std::string text) {
  const ThemeSpec& spec = UseTheme();
  return Text(SanitizeUtf8(text)).Style(
      TextStyle{Font::System(font_size::kCaption), spec.colors.on_surface_variant});
}

[[huxerui::composable]] View ErrorText(std::string text) {
  const ThemeSpec& spec = UseTheme();
  return Text(SanitizeUtf8(text)).Style(
      TextStyle{Font::System(font_size::kChip).WithWeight(FontWeight::SemiBold), spec.colors.error});
}

[[huxerui::composable]] View MonospaceField(View field) {
  TextFieldStyle style = UseEnvironment<TextFieldStyle>();
  style.text_style.font = Font::Monospace(13.0F);
  style.floating_label_style.font = Font::Monospace(11.0F);
  ThemeDefinition definition = OverrideTextFieldStyle(std::move(style));
  View field_view = std::move(field);
  return Theme(std::move(definition), std::move(field_view));
}

[[huxerui::composable]] View PasswordField(State<TextEditingValue> value, StringVariant label,
                                           std::function<void()> on_submitted) {
  auto visible = UseState(false);
  const bool is_visible = visible.Get();
  TextField field = TextField(value)
                        .Label(std::move(label))
                        .Variant(TextFieldVariant::Outlined)
                        .LineLimits(TextFieldLineLimits::SingleLine())
                        .Secure(!is_visible)
                        .TrailingIcon(is_visible ? app::images::visibility_off
                                                 : app::images::visibility,
                                      is_visible ? app::strings::password_hide_label
                                                 : app::strings::password_show_label)
                        .OnTrailingIconClick([visible] { visible = !visible.Get(); })
                        .OnChanged([value](const TextEditingValue& next) { value = next; });
  if (on_submitted) {
    return std::move(field).OnSubmitted(std::move(on_submitted));
  }
  return field;
}

[[huxerui::composable]] View DialogCard(View content) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  View card = std::move(content);
  return std::move(card).With(Background{VisualFill{spec.colors.surface_container_highest}},
                              CornerRadius{10.0F}, Border{semantic.border_subtle, 1.0F},
                              Padding{EdgeInsets::Symmetric(20.0F, 18.0F)});
}

namespace detail {

bool UseDelayedLoading(bool loading, int delay_ms) {
  auto visible = UseState(delay_ms <= 0 && loading);
  auto tasks = UseTaskScope();
  Lifecycle(
      [loading, delay_ms, visible, tasks]() mutable -> std::function<void()> {
        if (!loading) {
          if (visible.Get()) {
            visible = false;
          }
          return [] {};
        }
        if (delay_ms <= 0) {
          if (!visible.Get()) {
            visible = true;
          }
          return [] {};
        }
        if (visible.Get()) {
          visible = false;
        }
        TaskHandle timer = tasks.Launch([delay_ms, visible]() mutable -> Task<void> {
          co_await Delay(std::chrono::milliseconds{delay_ms});
          visible = true;
        });
        return [timer] { timer.Cancel(); };
      },
      loading, delay_ms);
  return loading && visible.Get();
}

} // namespace detail

namespace {

Views LoadingIndicatorItems(const std::string& resolved_label, View action = {}) {
  Views items;
  items.Add(ProgressCircle());
  if (!resolved_label.empty()) {
    items.Add(MutedText(resolved_label));
  }
  if (static_cast<bool>(action)) {
    items.Add(std::move(action));
  }
  return items;
}

} // namespace

[[huxerui::composable]] View LoadingState(StringVariant label, int delay_ms, View action) {
  const bool show_spinner = detail::UseDelayedLoading(true, delay_ms);
  const std::string resolved = UseString(std::move(label));
  if (!show_spinner) {
    return Column{}.With(Grow(1.0F));
  }
  return Column{LoadingIndicatorItems(resolved, std::move(action))}.With(
      Grow(1.0F), MainAlign{MainAxisAlignment::Center}, CrossAlign{CrossAxisAlignment::Center},
      Spacing{10.0F});
}

[[huxerui::composable]] View LoadingOverlay(View content, bool loading, StringVariant label,
                                            int delay_ms, View action) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  const bool show_spinner = detail::UseDelayedLoading(loading, delay_ms);
  const std::string resolved = UseString(std::move(label));
  Views layers;
  layers.Add(std::move(content));
  if (show_spinner) {
    View badge = Column{LoadingIndicatorItems(resolved, std::move(action))}.With(
        Padding{EdgeInsets::Symmetric(20.0F, 14.0F)}, Spacing{10.0F},
        CrossAlign{CrossAxisAlignment::Center}, CornerRadius{10.0F},
        Background{VisualFill{spec.colors.surface_container_highest}},
        Border{semantic.border_subtle, 1.0F});
    View scrim =
        Column{}
            .With(CornerRadius{8.0F},
                  Background{VisualFill{WithAlpha(spec.colors.background, 0.56F)}})
            .On<ViewEvents::PointerIntercept>([](const PointerEvent&) { return true; });
    View centered_badge = Column{std::move(badge)}.With(
        MainAlign{MainAxisAlignment::Center}, CrossAlign{CrossAxisAlignment::Center});
    layers.Add(std::move(scrim));
    layers.Add(std::move(centered_badge));
  }
  return Stack{std::move(layers)}.With(
      Align{HorizontalAlignment::Stretch, VerticalAlignment::Stretch});
}

} // namespace dbpp::ui
