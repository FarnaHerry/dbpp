// Database and SQL script file associations: per-extension preferences, restore targets and
// desktop integration. Query and apply on a worker, never during composition.
export module dbpp.file_associations;

import std;

export namespace dbpp {

inline constexpr std::array<std::string_view, 5> kAssociatedExtensions{
    ".db", ".db3", ".sqlite", ".sqlite3", ".sql"};
using ExtensionSelection = std::array<bool, kAssociatedExtensions.size()>;

struct FileAssociations {
  ExtensionSelection selected{};
  std::array<std::string, kAssociatedExtensions.size()> previous{};

  bool operator==(const FileAssociations&) const = default;
};

enum class AssociationStatus { Ready, Applied, ConfirmInSystem, Failed, NoPrevious, SharedType };

struct AssociationReport {
  FileAssociations settings;
  AssociationStatus status = AssociationStatus::Ready;
  std::array<std::string, kAssociatedExtensions.size()> current_apps{};
  std::string failed_extensions{};
};

[[nodiscard]] std::string EncodeFileAssociations(const FileAssociations& settings);
[[nodiscard]] FileAssociations DecodeFileAssociations(std::string_view value);
[[nodiscard]] AssociationReport QueryFileAssociations(const FileAssociations& saved);
[[nodiscard]] AssociationReport ApplyFileAssociations(const FileAssociations& saved,
                                                      ExtensionSelection requested);

} // namespace dbpp
