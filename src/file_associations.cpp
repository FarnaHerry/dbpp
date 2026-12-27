module dbpp.file_associations;

import std;

namespace dbpp {

// Use the suffix as the key so reordering the controls never changes ownership.
std::string EncodeFileAssociations(const FileAssociations& settings) {
  std::ostringstream out;
  for (std::size_t i = 0; i < kAssociatedExtensions.size(); ++i) {
    if (settings.selected[i] || !settings.previous[i].empty()) {
      out << kAssociatedExtensions[i] << ' ' << settings.selected[i] << ' '
          << std::quoted(settings.previous[i]) << ' ';
    }
  }
  return std::move(out).str();
}

FileAssociations DecodeFileAssociations(std::string_view value) {
  FileAssociations settings;
  std::istringstream input{std::string(value)};
  std::string extension;
  bool selected = false;
  std::string previous;
  while (input >> extension >> selected >> std::quoted(previous)) {
    const auto it = std::ranges::find(kAssociatedExtensions, extension);
    if (it != kAssociatedExtensions.end()) {
      const auto i = static_cast<std::size_t>(it - kAssociatedExtensions.begin());
      settings.selected[i] = selected;
      settings.previous[i] = previous;
    }
  }
  return settings;
}

} // namespace dbpp
