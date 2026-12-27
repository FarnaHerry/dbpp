module;

#include <cerrno>
#include <cstdlib>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

module dbpp.file_associations;

import std;

namespace dbpp {
namespace {

namespace fs = std::filesystem;

fs::path UserDataDirectory() {
  if (const auto* data = std::getenv("XDG_DATA_HOME"); data && fs::path(data).is_absolute()) {
    return data;
  }
  if (const auto* home = std::getenv("HOME"); home && fs::path(home).is_absolute()) {
    return fs::path(home) / ".local/share";
  }
  throw std::runtime_error("No user data directory");
}

bool RefreshCache(std::string program, const fs::path& directory) {
  std::string path = directory.string();
  char* args[] = {program.data(), path.data(), nullptr};
  pid_t child{};
  if (posix_spawnp(&child, args[0], nullptr, nullptr, args, environ) != 0) {
    return false;
  }
  int status{};
  while (waitpid(child, &status, 0) < 0) {
    if (errno != EINTR) {
      return false;
    }
  }
  return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::string DesktopExecutable(const std::string& path) {
  if (path.find_first_of("\n\r") != std::string::npos) {
    throw std::runtime_error("Invalid desktop executable");
  }
  std::string quoted = "\"";
  for (char c : path) {
    if (c == '%') {
      quoted += '%';
    } else if (c == '\\') {
      quoted += "\\\\\\\\";
      continue;
    } else if (c == '"' || c == '$' || c == '`') {
      quoted += "\\\\";
    }
    quoted += c;
  }
  return quoted + "\"";
}

// SQLite extensions normally share one MIME type. A more specific subtype
// for each checked suffix leaves existing defaults (including KDE's) intact.
// Removing the glob lets the desktop resolve the original association again.
struct DesktopFiles {
  std::string xml;
  std::string desktop;
};

std::string MimeType(const std::string& extension) {
  return extension == ".sql" ? "application/x-dbpp-sql" : "application/x-dbpp-sqlite-" + extension.substr(1);
}

DesktopFiles GenerateFiles(const ExtensionSelection& selected) {
  if (std::ranges::none_of(selected, std::identity{})) {
    return {};
  }
  DesktopFiles files;
  const auto executable = fs::read_symlink("/proc/self/exe").string();
  files.xml = "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n";
  files.desktop = "[Desktop Entry]\nType=Application\nName=db++\nNoDisplay=true\n"
                  "Icon=dbpp\nStartupWMClass=dbpp\n";
  // A removed system package must not leave a launchable dead shortcut.
  if (!executable.contains('\\')) {
    files.desktop += "TryExec=" + executable + "\n";
  }
  files.desktop += "Exec=" + DesktopExecutable(executable) + " %f\nMimeType=";
  for (std::size_t i = 0; i < selected.size(); ++i) {
    if (!selected[i]) {
      continue;
    }
    const std::string extension(kAssociatedExtensions[i]);
    const auto type = MimeType(extension);
    const bool script = extension == ".sql";
    const std::string description = script ? "SQL script" : "SQLite 3 database";
    const std::string parent = script ? "application/sql" : "application/vnd.sqlite3";
    files.xml += "  <mime-type type=\"" + type + "\">\n"
                 "    <comment>" + description + "</comment>\n"
                 "    <sub-class-of type=\"" + parent + "\"/>\n"
                 "    <glob pattern=\"*" + extension + "\" weight=\"60\"/>\n"
                 "  </mime-type>\n";
    files.desktop += type + ";";
  }
  files.xml += "</mime-info>\n";
  files.desktop += "\n";
  return files;
}

std::string ReadFile(const fs::path& path) {
  if (!fs::exists(path)) {
    return {};
  }
  std::ifstream in(path);
  if (!in) {
    throw std::runtime_error("Cannot read association file");
  }
  return {std::istreambuf_iterator<char>(in), {}};
}

void ReplaceFile(const fs::path& path, const std::string& contents) {
  if (contents.empty()) {
    fs::remove(path);
    return;
  }
  fs::create_directories(path.parent_path());
  const auto temp = path.string() + ".tmp." + std::to_string(getpid());
  try {
    std::ofstream out(temp, std::ios::noreplace);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    out << contents;
    out.close();
    fs::rename(temp, path);
  } catch (...) {
    std::error_code ec;
    fs::remove(temp, ec);
    throw;
  }
}

struct DesktopPaths {
  fs::path data = UserDataDirectory();
  fs::path xml = data / "mime/packages/dbpp-defaults.xml";
  fs::path desktop = data / "applications/dbpp-defaults.desktop";

  void Install(const DesktopFiles& files) const {
    ReplaceFile(desktop, files.desktop);
    ReplaceFile(xml, files.xml);
    const bool mime_ok = RefreshCache("update-mime-database", data / "mime");
    const bool desktop_ok = RefreshCache("update-desktop-database", data / "applications");
    if (!mime_ok || !desktop_ok) {
      throw std::runtime_error("Cannot refresh desktop caches");
    }
  }
};

} // namespace

AssociationReport QueryFileAssociations(const FileAssociations& saved) {
  AssociationReport report{.settings = saved};
  try {
    const DesktopPaths paths;
    const auto xml = ReadFile(paths.xml);
    const auto desktop = ReadFile(paths.desktop);
    for (std::size_t i = 0; i < kAssociatedExtensions.size(); ++i) {
      const auto ext = std::string(kAssociatedExtensions[i]);
      report.settings.selected[i] =
          xml.contains("pattern=\"*" + ext + "\"") &&
          desktop.contains(MimeType(ext) + ";");
    }
  } catch (const std::exception&) {
    report.status = AssociationStatus::Failed;
  }
  return report;
}

AssociationReport ApplyFileAssociations(const FileAssociations& saved,
                                        ExtensionSelection requested) {
  AssociationReport report{.settings = saved};
  try {
    const DesktopPaths paths;
    const DesktopFiles old{ReadFile(paths.xml), ReadFile(paths.desktop)};
    const auto next = GenerateFiles(requested);
    try {
      paths.Install(next);
    } catch (...) {
      paths.Install(old);
      throw;
    }
    report.settings.selected = requested;
    report.status = AssociationStatus::Applied;
  } catch (const std::exception&) {
    report.status = AssociationStatus::Failed;
  }
  return report;
}

} // namespace dbpp
