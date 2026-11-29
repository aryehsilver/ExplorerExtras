#include "Settings.h"

#include <windows.h>

#include <string>

#include "Paths.h"

namespace ee {
namespace {

constexpr wchar_t kSection[] = L"ExplorerExtras";

std::wstring IniPath() {
    const std::wstring& dir = AppDataDir();
    if (dir.empty()) return {};
    return dir + L"\\settings.ini";
}

bool ReadBool(const std::wstring& path, const wchar_t* key, bool fallback) {
    return GetPrivateProfileIntW(kSection, key, fallback ? 1 : 0, path.c_str()) != 0;
}

void WriteBool(const std::wstring& path, const wchar_t* key, bool value) {
    WritePrivateProfileStringW(kSection, key, value ? L"1" : L"0", path.c_str());
}

std::wstring ReadString(const std::wstring& path, const wchar_t* key) {
    wchar_t value[256]{};
    GetPrivateProfileStringW(kSection, key, L"", value, ARRAYSIZE(value), path.c_str());
    return value;
}

}  // namespace

Settings LoadSettings() {
    Settings s;
    const std::wstring path = IniPath();
    if (path.empty()) return s;
    s.enabled = ReadBool(path, L"Enabled", s.enabled);
    s.navigateUpOnDoubleClick = ReadBool(path, L"NavigateUpOnDoubleClick", s.navigateUpOnDoubleClick);
    s.subfolderTips = ReadBool(path, L"SubfolderTips", s.subfolderTips);
    s.folderItemCounts = ReadBool(path, L"FolderItemCounts", s.folderItemCounts);
    s.filePreviews = ReadBool(path, L"FilePreviews", s.filePreviews);
    s.mediaPlayback = ReadBool(path, L"MediaPlayback", s.mediaPlayback);
    s.mediaAutoPlay = ReadBool(path, L"MediaAutoPlay", s.mediaAutoPlay);
    s.rememberRecentFolders = ReadBool(path, L"RememberRecentFolders", s.rememberRecentFolders);
    s.runAtStartup = ReadBool(path, L"RunAtStartup", s.runAtStartup);
    s.checkForUpdates = ReadBool(path, L"CheckForUpdates", s.checkForUpdates);
    s.startMenuShortcutMade = ReadBool(path, L"StartMenuShortcutMade", s.startMenuShortcutMade);
    s.updateAnnounced = ReadString(path, L"UpdateAnnounced");
    return s;
}

void SaveSettings(const Settings& settings) {
    const std::wstring path = IniPath();
    if (path.empty()) return;
    WriteBool(path, L"Enabled", settings.enabled);
    WriteBool(path, L"NavigateUpOnDoubleClick", settings.navigateUpOnDoubleClick);
    WriteBool(path, L"SubfolderTips", settings.subfolderTips);
    WriteBool(path, L"FolderItemCounts", settings.folderItemCounts);
    WriteBool(path, L"FilePreviews", settings.filePreviews);
    WriteBool(path, L"MediaPlayback", settings.mediaPlayback);
    WriteBool(path, L"MediaAutoPlay", settings.mediaAutoPlay);
    WriteBool(path, L"RememberRecentFolders", settings.rememberRecentFolders);
    WriteBool(path, L"RunAtStartup", settings.runAtStartup);
    WriteBool(path, L"CheckForUpdates", settings.checkForUpdates);
    WriteBool(path, L"StartMenuShortcutMade", settings.startMenuShortcutMade);
    WritePrivateProfileStringW(kSection, L"UpdateAnnounced", settings.updateAnnounced.c_str(),
                               path.c_str());
}

RuntimeConfig& Config() {
    static RuntimeConfig config;
    return config;
}

void ApplyToConfig(const Settings& settings) {
    Config().enabled.store(settings.enabled, std::memory_order_relaxed);
    Config().navigateUpOnDoubleClick.store(settings.navigateUpOnDoubleClick, std::memory_order_relaxed);
    Config().subfolderTips.store(settings.subfolderTips, std::memory_order_relaxed);
    Config().folderItemCounts.store(settings.folderItemCounts, std::memory_order_relaxed);
    Config().filePreviews.store(settings.filePreviews, std::memory_order_relaxed);
    Config().mediaPlayback.store(settings.mediaPlayback, std::memory_order_relaxed);
    Config().mediaAutoPlay.store(settings.mediaAutoPlay, std::memory_order_relaxed);
    Config().rememberRecentFolders.store(settings.rememberRecentFolders, std::memory_order_relaxed);
}

}  // namespace ee
