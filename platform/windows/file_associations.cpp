module;

#include <windows.h>
#include <shellapi.h>
#include <shlwapi.h>

module dbpp.file_associations;

import std;

namespace dbpp {
namespace {

std::wstring AssociationString(const std::wstring& extension, ASSOCSTR field) {
  DWORD length = 0;
  AssocQueryStringW(ASSOCF_NONE, field, extension.c_str(), L"open", nullptr, &length);
  if (!length) {
    return {};
  }
  std::wstring value(length, L'\0');
  if (AssocQueryStringW(ASSOCF_NONE, field, extension.c_str(), L"open", value.data(),
                        &length) != S_OK) {
    return {};
  }
  value.resize(length - 1);
  return value;
}

std::string Utf8(const std::wstring& text) {
  const int size = static_cast<int>(text.size());
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.data(), size, nullptr, 0, nullptr, nullptr);
  if (bytes <= 0) {
    return {};
  }
  std::string result(bytes, '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), size, result.data(), bytes, nullptr, nullptr);
  return result;
}

bool Registered(HKEY hive) {
  return RegGetValueW(hive, L"Software\\RegisteredApplications", L"dbpp", RRF_RT_REG_SZ,
                      nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

} // namespace

AssociationReport QueryFileAssociations(const FileAssociations& saved) {
  AssociationReport report{.settings = saved};
  for (std::size_t i = 0; i < kAssociatedExtensions.size(); ++i) {
    const auto ext = kAssociatedExtensions[i];
    const std::wstring wide(ext.begin(), ext.end());
    const auto exe = AssociationString(wide, ASSOCSTR_EXECUTABLE);
    const auto filename = std::filesystem::path(exe).filename().wstring();
    report.settings.selected[i] = _wcsicmp(filename.c_str(), L"dbpp.exe") == 0;
    const auto name = AssociationString(wide, ASSOCSTR_FRIENDLYAPPNAME);
    report.current_apps[i] = report.settings.selected[i] ? "db++" : Utf8(name.empty() ? filename : name);
  }
  return report;
}

AssociationReport ApplyFileAssociations(const FileAssociations& saved,
                                        ExtensionSelection requested) {
  auto report = QueryFileAssociations(saved);
  // Windows owns UserChoice. Direct the user to the registered app and keep
  // the previous app's name available while they confirm or undo a change.
  const wchar_t* uri = L"ms-settings:defaultapps";
  if (Registered(HKEY_CURRENT_USER)) {
    uri = L"ms-settings:defaultapps?registeredAppUser=dbpp";
  } else if (Registered(HKEY_LOCAL_MACHINE)) {
    uri = L"ms-settings:defaultapps?registeredAppMachine=dbpp";
  }
  const auto result = ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
  if (reinterpret_cast<std::intptr_t>(result) <= 32) {
    report.status = AssociationStatus::Failed;
    return report;
  }
  for (std::size_t i = 0; i < requested.size(); ++i) {
    if (requested[i] && !report.settings.selected[i]) {
      report.settings.previous[i] = report.current_apps[i];
    }
  }
  report.settings.selected = requested;
  report.status = AssociationStatus::ConfirmInSystem;
  return report;
}

} // namespace dbpp
