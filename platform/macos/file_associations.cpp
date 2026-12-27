module dbpp.file_associations;

import std;

extern "C" char* DbppMacContentType(const char* suffix);
extern "C" char* DbppMacDefaultBundle(const char* identifier, char** name);
extern "C" bool DbppMacSetDefault(const char* identifier, const char* bundle);

namespace dbpp {
namespace {

std::string TakeString(char* value) {
  const std::unique_ptr<char, decltype(&std::free)> owned(value, &std::free);
  return value ? value : "";
}

struct MacDefaults {
  AssociationReport report;
  std::array<std::string, kAssociatedExtensions.size()> types;
  std::array<std::string, kAssociatedExtensions.size()> bundles;

  explicit MacDefaults(const FileAssociations& saved) {
    report.settings = saved;
    for (std::size_t i = 0; i < types.size(); ++i) {
      types[i] = TakeString(DbppMacContentType(kAssociatedExtensions[i].data() + 1));
      if (types[i].empty()) {
        report.status = AssociationStatus::Failed;
        report.failed_extensions = kAssociatedExtensions[i];
        return;
      }
      char* name = nullptr;
      bundles[i] = TakeString(DbppMacDefaultBundle(types[i].c_str(), &name));
      report.current_apps[i] = TakeString(name);
      report.settings.selected[i] = bundles[i] == "dev.farna.dbpp";
    }
  }
};

} // namespace

AssociationReport QueryFileAssociations(const FileAssociations& saved) {
  return MacDefaults(saved).report;
}

AssociationReport ApplyFileAssociations(const FileAssociations& saved,
                                        ExtensionSelection requested) {
  MacDefaults current(saved);
  auto& report = current.report;
  if (report.status == AssociationStatus::Failed) {
    return report;
  }
  // Other installed apps may declare one UTI for more than one suffix.
  // Never silently change an unchecked extension.
  for (std::size_t i = 0; i < requested.size(); ++i) {
    for (std::size_t j = 0; j < i; ++j) {
      if (current.types[i] == current.types[j] && requested[i] != requested[j]) {
        report.status = AssociationStatus::SharedType;
        report.failed_extensions = std::string(kAssociatedExtensions[j]) + ", " +
                                   std::string(kAssociatedExtensions[i]);
        return report;
      }
    }
  }
  report.status = AssociationStatus::Applied;
  for (std::size_t i = 0; i < requested.size(); ++i) {
    if (requested[i] == saved.selected[i] || requested[i] == report.settings.selected[i]) {
      continue;
    }
    const auto& prior = saved.previous[i];
    if (!requested[i] && prior.empty()) {
      report.status = AssociationStatus::NoPrevious;
      report.failed_extensions = kAssociatedExtensions[i];
      break;
    }
    const auto& type = current.types[i];
    if (!DbppMacSetDefault(type.c_str(), requested[i] ? nullptr : prior.c_str())) {
      report.status = AssociationStatus::Failed;
      report.failed_extensions = kAssociatedExtensions[i];
      break;
    }
    for (std::size_t j = i; j < requested.size(); ++j) {
      if (current.types[j] == type) {
        report.settings.selected[j] = requested[i];
        report.settings.previous[j] = requested[i] ? current.bundles[j] : std::string{};
      }
    }
  }
  auto updated = QueryFileAssociations(report.settings);
  if (updated.status != AssociationStatus::Failed) {
    updated.status = report.status;
    updated.failed_extensions = report.failed_extensions;
  }
  return updated;
}

} // namespace dbpp
