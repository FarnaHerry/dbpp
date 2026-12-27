#include <huxerui/codeeditor.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ui/ui_common.h"

namespace dbpp {

using namespace huxerui;
using namespace huxerui::codeeditor;
using namespace dbpp::ui;

namespace {

constexpr char kRunStatementIcon[] = "run-statement";

std::size_t Utf8SequenceLength(unsigned char lead) noexcept {
  if (lead < 0x80U) return 1;
  if ((lead & 0xE0U) == 0xC0U) return 2;
  if ((lead & 0xF0U) == 0xE0U) return 3;
  if ((lead & 0xF8U) == 0xF0U) return 4;
  return 1;
}

std::uint32_t Utf16OffsetInLine(std::string_view line, std::size_t byte_pos) {
  return static_cast<std::uint32_t>(Utf8ByteOffsetToUtf16Offset(line, byte_pos));
}

bool IsSqlKeyword(std::string_view word) {
  static const std::unordered_set<std::string_view> kKeywords = {
      "SELECT",   "FROM",      "WHERE",    "JOIN",       "INNER",     "LEFT",     "RIGHT",
      "FULL",     "OUTER",     "CROSS",    "ON",         "USING",     "AS",       "DISTINCT",
      "ALL",      "INSERT",    "INTO",     "VALUES",     "UPDATE",    "SET",      "DELETE",
      "CREATE",   "ALTER",     "DROP",     "TRUNCATE",   "REPLACE",   "TABLE",    "VIEW",
      "INDEX",    "TRIGGER",   "FUNCTION", "PROCEDURE",  "DATABASE",  "SCHEMA",   "TEMP",
      "TEMPORARY","IF",        "EXISTS",   "NOT",        "NULL",      "AND",      "OR",
      "IN",       "IS",        "LIKE",     "ILIKE",      "GLOB",      "MATCH",    "BETWEEN",
      "CASE",     "WHEN",      "THEN",     "ELSE",       "END",       "ORDER",    "BY",
      "ASC",      "DESC",      "GROUP",    "HAVING",     "LIMIT",     "OFFSET",   "UNION",
      "INTERSECT","EXCEPT",    "WITH",     "RECURSIVE",  "RETURNING", "PRIMARY",  "KEY",
      "FOREIGN",  "REFERENCES","UNIQUE",   "CHECK",      "DEFAULT",   "AUTOINCREMENT",
      "CONSTRAINT","BEGIN",    "COMMIT",   "ROLLBACK",   "TRANSACTION","PRAGMA",  "EXPLAIN",
      "ANALYZE",  "VACUUM",    "ATTACH",   "DETACH",     "USE",       "SHOW",     "DESCRIBE",
      "TRUE",     "FALSE",     "CAST",     "ADD",        "COLUMN",    "RENAME",   "TO",
  };
  if (word.empty() || word.size() > 24) {
    return false;
  }
  std::string upper;
  upper.reserve(word.size());
  for (unsigned char ch : word) {
    upper.push_back(static_cast<char>(std::toupper(ch)));
  }
  return kKeywords.contains(upper);
}

void EmitSpan(std::vector<StyleSpan>& out, std::string_view line, std::size_t bstart,
              std::size_t bend, EditorStyle style) {
  if (bend <= bstart) {
    return;
  }
  const std::uint32_t col = Utf16OffsetInLine(line, bstart);
  const std::uint32_t len =
      static_cast<std::uint32_t>(Utf8ByteOffsetToUtf16Offset(line.substr(bstart, bend - bstart),
                                                             bend - bstart));
  if (len > 0) {
    out.push_back(StyleSpan{col, len, static_cast<std::uint32_t>(style)});
  }
}

void HighlightRedisLine(std::string_view line, bool emit, std::vector<StyleSpan>& out) {
  if (!emit) {
    return;
  }
  std::size_t i = 0;
  bool seen_command = false;
  while (i < line.size()) {
    const unsigned char c = static_cast<unsigned char>(line[i]);
    if (std::isspace(c) != 0) {
      ++i;
      continue;
    }
    if (line[i] == '#' && !seen_command) {
      EmitSpan(out, line, i, line.size(), EditorStyle::Comment);
      return;
    }
    if (line[i] == '"' || line[i] == '\'') {
      const char q = line[i];
      const std::size_t start = i++;
      while (i < line.size()) {
        if (line[i] == '\\' && q == '"' && i + 1 < line.size()) {
          i += 2;
          continue;
        }
        if (line[i] == q) {
          ++i;
          break;
        }
        ++i;
      }
      EmitSpan(out, line, start, i, EditorStyle::String);
      seen_command = true;
      continue;
    }
    const std::size_t start = i;
    while (i < line.size() && std::isspace(static_cast<unsigned char>(line[i])) == 0) {
      ++i;
    }
    if (!seen_command) {
      EmitSpan(out, line, start, i, EditorStyle::Keyword);
      seen_command = true;
    } else {
      bool all_digits = true;
      for (std::size_t k = start; k < i; ++k) {
        const char ch = line[k];
        if (!std::isdigit(static_cast<unsigned char>(ch)) && !(k == start && ch == '-')) {
          all_digits = false;
          break;
        }
      }
      if (all_digits && !(i - start == 1 && line[start] == '-')) {
        EmitSpan(out, line, start, i, EditorStyle::Number);
      }
    }
  }
}

void HighlightSqlLine(std::string_view line, Dialect dialect, bool& in_block_comment,
                      bool& in_single_quote, bool emit, std::vector<StyleSpan>& out) {
  std::size_t i = 0;
  while (i < line.size()) {
    if (in_block_comment) {
      const std::size_t start = i;
      const std::size_t close = line.find("*/", i);
      if (close == std::string_view::npos) {
        if (emit) EmitSpan(out, line, start, line.size(), EditorStyle::Comment);
        return;
      }
      i = close + 2;
      in_block_comment = false;
      if (emit) EmitSpan(out, line, start, i, EditorStyle::Comment);
      continue;
    }
    if (in_single_quote) {
      const std::size_t start = i;
      while (i < line.size()) {
        if (dialect == Dialect::Mysql && line[i] == '\\' && i + 1 < line.size()) {
          i += 2;
          continue;
        }
        if (line[i] == '\'') {
          if (i + 1 < line.size() && line[i + 1] == '\'') {
            i += 2;
            continue;
          }
          ++i;
          in_single_quote = false;
          break;
        }
        ++i;
      }
      if (emit) EmitSpan(out, line, start, i, EditorStyle::String);
      continue;
    }

    const char c = line[i];
    if (std::isspace(static_cast<unsigned char>(c)) != 0) {
      ++i;
      continue;
    }
    if (c == '-' && i + 1 < line.size() && line[i + 1] == '-') {
      if (emit) EmitSpan(out, line, i, line.size(), EditorStyle::Comment);
      return;
    }
    if (c == '/' && i + 1 < line.size() && line[i + 1] == '*') {
      const std::size_t start = i;
      const std::size_t close = line.find("*/", i + 2);
      if (close == std::string_view::npos) {
        in_block_comment = true;
        if (emit) EmitSpan(out, line, start, line.size(), EditorStyle::Comment);
        return;
      }
      i = close + 2;
      if (emit) EmitSpan(out, line, start, i, EditorStyle::Comment);
      continue;
    }
    if (c == '\'') {
      const std::size_t start = i++;
      in_single_quote = true;
      while (i < line.size()) {
        if (dialect == Dialect::Mysql && line[i] == '\\' && i + 1 < line.size()) {
          i += 2;
          continue;
        }
        if (line[i] == '\'') {
          if (i + 1 < line.size() && line[i + 1] == '\'') {
            i += 2;
            continue;
          }
          ++i;
          in_single_quote = false;
          break;
        }
        ++i;
      }
      if (emit) EmitSpan(out, line, start, i, EditorStyle::String);
      continue;
    }
    if (c == '"' || c == '`') {
      const char q = c;
      const std::size_t start = i++;
      while (i < line.size()) {
        if (line[i] == q) {
          if (i + 1 < line.size() && line[i + 1] == q) {
            i += 2;
            continue;
          }
          ++i;
          break;
        }
        ++i;
      }
      if (emit) EmitSpan(out, line, start, i, EditorStyle::Variable);
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
      const std::size_t start = i++;
      while (i < line.size() &&
             (std::isalnum(static_cast<unsigned char>(line[i])) != 0 || line[i] == '.')) {
        ++i;
      }
      if (emit) EmitSpan(out, line, start, i, EditorStyle::Number);
      continue;
    }
    if (std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_') {
      const std::size_t start = i++;
      while (i < line.size() &&
             (std::isalnum(static_cast<unsigned char>(line[i])) != 0 || line[i] == '_')) {
        ++i;
      }
      if (emit) {
        const std::string_view word = line.substr(start, i - start);
        if (IsSqlKeyword(word)) {
          EmitSpan(out, line, start, i, EditorStyle::Keyword);
        } else {
          std::size_t probe = i;
          while (probe < line.size() && std::isspace(static_cast<unsigned char>(line[probe])) != 0) {
            ++probe;
          }
          if (probe < line.size() && line[probe] == '(') {
            EmitSpan(out, line, start, i, EditorStyle::Function);
          }
        }
      }
      continue;
    }
    if (c == ';' || c == ',' || c == '(' || c == ')') {
      if (emit) EmitSpan(out, line, i, i + 1, EditorStyle::Punctuation);
    }
    ++i;
  }
}

class SqlDecorationProvider final : public DecorationProvider {
public:
  explicit SqlDecorationProvider(Dialect dialect)
      : dialect_(static_cast<int>(dialect)) {}

  void SetDialect(Dialect dialect) noexcept {
    dialect_.store(static_cast<int>(dialect), std::memory_order_release);
  }

  [[nodiscard]] std::set<DecorationType> GetCapabilities() const override {
    return {DecorationType::SyntaxHighlight, DecorationType::GutterIcon};
  }

  Task<void> ProvideDecorations(DecorationContext context, DecorationReceiver receiver) override {
    if (!context.document.IsValid() || receiver.IsCancelled()) {
      co_return;
    }
    const Dialect dialect = static_cast<Dialect>(dialect_.load(std::memory_order_acquire));
    const std::string text = context.document.GetText();
    const std::string_view doc(text);
    DecorationResult result;
    result.gutter_icons.mode = ApplyMode::ReplaceAll;
    result.syntax_spans.mode = ApplyMode::ReplaceRange;

    // 1. Clickable gutter execution icons aligned with each executable statement's start line.
    const std::vector<SqlStatementSpan> spans = SplitExecutableScriptSpans(doc, dialect);
    std::size_t scan_pos = 0;
    std::size_t scan_line = 0;
    std::size_t last_icon_line = static_cast<std::size_t>(-1);
    for (const SqlStatementSpan& span : spans) {
      const std::size_t target = std::min(span.start_byte, doc.size());
      while (scan_pos < target) {
        if (doc[scan_pos] == '\n') {
          ++scan_line;
        }
        ++scan_pos;
      }
      if (scan_line != last_icon_line) {
        last_icon_line = scan_line;
        result.gutter_icons.values[scan_line].push_back(GutterIcon{kRunStatementIcon});
      }
    }

    // 2. Visible-range syntax highlighting.
    if (context.requested_line_range.end >= 0) {
      const std::size_t vis_start =
          context.requested_line_range.start > 0
              ? static_cast<std::size_t>(context.requested_line_range.start)
              : 0;
      const std::size_t vis_end = static_cast<std::size_t>(context.requested_line_range.end);

      bool in_block_comment = false;
      bool in_single_quote = false;
      std::size_t line_idx = 0;
      std::size_t line_start = 0;
      while (line_start <= doc.size() && line_idx <= vis_end) {
        const std::size_t nl = doc.find('\n', line_start);
        std::size_t line_end = (nl == std::string_view::npos) ? doc.size() : nl;
        if (line_end > line_start && doc[line_end - 1] == '\r') {
          --line_end;
        }
        const std::string_view line_view = doc.substr(line_start, line_end - line_start);
        const bool emit = line_idx >= vis_start;
        std::vector<StyleSpan> line_spans;
        if (dialect == Dialect::Redis) {
          HighlightRedisLine(line_view, emit, line_spans);
        } else {
          HighlightSqlLine(line_view, dialect, in_block_comment, in_single_quote, emit, line_spans);
        }
        if (emit && !line_spans.empty()) {
          result.syntax_spans.values.emplace(line_idx, std::move(line_spans));
        }
        if (nl == std::string_view::npos) {
          break;
        }
        line_start = nl + 1;
        ++line_idx;
      }
    }

    receiver.Accept(std::move(result));
    co_return;
  }

private:
  std::atomic<int> dialect_{0};
};

} // namespace

std::int64_t Utf8ByteOffsetToUtf16Offset(std::string_view utf8, std::size_t byte_offset) {
  const std::size_t target = std::min(byte_offset, utf8.size());
  std::size_t i = 0;
  std::int64_t utf16 = 0;
  while (i < target) {
    const unsigned char lead = static_cast<unsigned char>(utf8[i]);
    const std::size_t seq_len = std::min(Utf8SequenceLength(lead), target - i);
    utf16 += (seq_len == 4) ? 2 : 1;
    i += seq_len;
  }
  return utf16;
}

std::size_t Utf16OffsetToUtf8ByteOffset(std::string_view utf8, std::int64_t utf16_offset) {
  if (utf16_offset <= 0) {
    return 0;
  }
  std::size_t i = 0;
  std::int64_t utf16 = 0;
  while (i < utf8.size() && utf16 < utf16_offset) {
    const unsigned char lead = static_cast<unsigned char>(utf8[i]);
    const std::size_t seq_len = std::min(Utf8SequenceLength(lead), utf8.size() - i);
    const std::int64_t units = (seq_len == 4) ? 2 : 1;
    if (utf16 + units > utf16_offset) {
      break;
    }
    utf16 += units;
    i += seq_len;
  }
  return i;
}

std::string ExtractSelectedTextByLineCol(std::string_view utf8,
                                         const SqlCodeSelection& selection) {
  if (selection.IsEmpty() || utf8.empty()) {
    return {};
  }
  std::uint32_t s_line = selection.start_line;
  std::uint32_t s_col = selection.start_col;
  std::uint32_t e_line = selection.end_line;
  std::uint32_t e_col = selection.end_col;
  if (s_line > e_line || (s_line == e_line && s_col > e_col)) {
    std::swap(s_line, e_line);
    std::swap(s_col, e_col);
  }

  std::string out;
  std::uint32_t cur_line = 0;
  std::size_t pos = 0;
  while (pos <= utf8.size() && cur_line <= e_line) {
    const std::size_t nl = utf8.find('\n', pos);
    std::size_t line_end = (nl == std::string_view::npos) ? utf8.size() : nl;
    if (line_end > pos && utf8[line_end - 1] == '\r') {
      --line_end;
    }
    if (cur_line >= s_line) {
      const std::string_view line_view = utf8.substr(pos, line_end - pos);
      const std::size_t from_b =
          (cur_line == s_line) ? Utf16OffsetToUtf8ByteOffset(line_view, s_col) : 0;
      const std::size_t to_b =
          (cur_line == e_line) ? Utf16OffsetToUtf8ByteOffset(line_view, e_col) : line_view.size();
      if (cur_line > s_line) {
        out.push_back('\n');
      }
      if (to_b > from_b) {
        out.append(line_view.substr(from_b, to_b - from_b));
      }
    }
    if (nl == std::string_view::npos) {
      break;
    }
    pos = nl + 1;
    ++cur_line;
  }
  return out;
}

std::vector<SqlStatementSpan> SplitExecutableScriptSpans(std::string_view script,
                                                         Dialect dialect) {
  if (dialect != Dialect::Redis) {
    return SplitSqlStatementSpans(script, dialect);
  }
  std::vector<SqlStatementSpan> spans;
  std::size_t line_start = 0;
  char in_quote = '\0';
  for (std::size_t i = 0; i <= script.size(); ++i) {
    const bool at_end = (i == script.size());
    const char c = at_end ? '\n' : script[i];
    if (!at_end) {
      if (in_quote != '\0') {
        if (c == '\\' && in_quote == '"' && i + 1 < script.size()) {
          ++i;
          continue;
        }
        if (c == in_quote) {
          in_quote = '\0';
        }
        continue;
      }
      if (c == '"' || c == '\'') {
        in_quote = c;
        continue;
      }
    }
    if (c == '\n' || at_end) {
      std::size_t s = line_start;
      std::size_t e = i;
      while (s < e && (script[s] == ' ' || script[s] == '\t' || script[s] == '\r')) {
        ++s;
      }
      while (e > s && (script[e - 1] == ' ' || script[e - 1] == '\t' || script[e - 1] == '\r')) {
        --e;
      }
      if (s < e && script[s] != '#') {
        spans.push_back(SqlStatementSpan{
            .sql = std::string(script.substr(s, e - s)),
            .start_byte = s,
            .end_byte = e,
        });
      }
      line_start = i + 1;
    }
  }
  return spans;
}

std::vector<std::string> StatementsStartingOnLine(std::string_view script, Dialect dialect,
                                                  std::uint32_t target_line) {
  const std::vector<SqlStatementSpan> spans = SplitExecutableScriptSpans(script, dialect);
  std::vector<std::string> out;
  std::size_t scan_pos = 0;
  std::uint32_t scan_line = 0;
  for (const SqlStatementSpan& span : spans) {
    const std::size_t target = std::min(span.start_byte, script.size());
    while (scan_pos < target) {
      if (script[scan_pos] == '\n') {
        ++scan_line;
      }
      ++scan_pos;
    }
    if (scan_line == target_line) {
      out.push_back(span.sql);
    } else if (scan_line > target_line) {
      break;
    }
  }
  return out;
}

[[huxerui::composable]] View SqlCodeEditorWithGutter(
    std::uint64_t tab_id, std::uint64_t editor_revision, const std::string& text,
    Dialect dialect, bool can_execute, std::function<void(std::string)> on_text_changed,
    std::function<void(SqlCodeSelection)> on_selection_changed,
    std::function<void(std::vector<std::string>)> on_run_statements) {
  const ThemeSpec& spec = UseTheme();
  const SemanticColors& semantic = UseEnvironment<SemanticColors>();
  auto controller = UseCodeEditor();
  auto provider_state = UseState(std::make_shared<SqlDecorationProvider>(dialect));
  auto doc_state = UseState(Document(text));
  auto rev_state = UseState(editor_revision);
  auto tab_state = UseState(tab_id);

  Document active_doc = doc_state.Get();
  if (rev_state.Get() != editor_revision || tab_state.Get() != tab_id) {
    active_doc = Document(text);
    doc_state = active_doc;
    rev_state = editor_revision;
    tab_state = tab_id;
  }

  const ImageAsset play_icon = UseImage(app::images::play_gutter);
  const auto install_icon_provider = [controller, play_icon, can_execute] {
    (void)controller.SetEditorIconProvider(
        [play_icon, can_execute](std::string_view icon_id) -> std::optional<ImageAsset> {
          if (icon_id == kRunStatementIcon && can_execute) {
            return play_icon;
          }
          return std::nullopt;
        });
  };

  Lifecycle(
      [provider = provider_state.Get(), controller, install_icon_provider, dialect] {
        provider->SetDialect(dialect);
        install_icon_provider();
        (void)controller.RequestDecorationRefresh();
        return [] {};
      },
      dialect, can_execute);

  EditorTheme editor_theme = EditorTheme::FromThemeSpec(spec);
  editor_theme.background_color = spec.colors.surface;
  editor_theme.gutter_background = spec.colors.surface_container_low;
  editor_theme.split_line_color = semantic.border_subtle;
  editor_theme.gutter_icon_color =
      can_execute ? semantic.success : WithAlpha(spec.colors.on_surface_variant, 0.38F);

  EditorOptions options;
  options.document = active_doc;
  options.settings.editor_text_size = 13.0F;
  options.settings.tab_size = 2;
  options.settings.insert_spaces = true;
  options.settings.wrap_mode = WrapMode::NONE;
  options.settings.gutter_sticky = true;
  options.settings.gutter_visible = true;
  options.settings.fold_arrow_mode = FoldArrowMode::AUTO;
  options.settings.line_number_margin = 6.0F;
  options.settings.max_gutter_icons = 1;
  options.theme = std::move(editor_theme);
  options.decoration_providers = {provider_state.Get()};

  View editor =
      CodeEditor(controller, std::move(options))
          .On<EditorEvents::DocumentLoaded>(
              [install_icon_provider] { install_icon_provider(); })
          .On<EditorEvents::TextChanged>(
              [controller, on_text_changed = std::move(on_text_changed)](
                  const TextChangedEvent&) {
                if (on_text_changed) {
                  if (const auto doc = controller.GetDocument()) {
                    on_text_changed(doc->GetText());
                  }
                }
              })
          .On<EditorEvents::SelectionChanged>(
              [on_selection_changed = std::move(on_selection_changed)](
                  const SelectionChangedEvent& ev) {
                if (!on_selection_changed) {
                  return;
                }
                if (ev.has_selection && ev.selection.has_value()) {
                  on_selection_changed(SqlCodeSelection{
                      .start_line = static_cast<std::uint32_t>(ev.selection->start.line),
                      .start_col = static_cast<std::uint32_t>(ev.selection->start.column),
                      .end_line = static_cast<std::uint32_t>(ev.selection->end.line),
                      .end_col = static_cast<std::uint32_t>(ev.selection->end.column),
                  });
                } else {
                  on_selection_changed(SqlCodeSelection{});
                }
              })
          .On<EditorEvents::GutterIconClicked>(
              [controller, fallback_text = text, dialect, can_execute,
               on_run_statements = std::move(on_run_statements)](
                  const GutterIconClickEvent& ev) {
                if (ev.icon_id != kRunStatementIcon || !can_execute || !on_run_statements) {
                  return;
                }
                std::string live = fallback_text;
                if (const auto doc = controller.GetDocument()) {
                  live = doc->GetText();
                }
                std::vector<std::string> stmts = StatementsStartingOnLine(
                    live, dialect, static_cast<std::uint32_t>(ev.line));
                if (!stmts.empty()) {
                  on_run_statements(std::move(stmts));
                }
              })
          .With(Frame{.height = 176.0F, .min_height = 120.0F})
          .Key("sql-code-editor-" + std::to_string(tab_id));

  return Column{std::move(editor)}.With(
      CornerRadius{6.0F}, Padding{EdgeInsets{1.0F}}, Background{VisualFill{spec.colors.surface}},
      Border{semantic.border_subtle, 1.0F}, CrossAlign{CrossAxisAlignment::Stretch});
}

} // namespace dbpp
