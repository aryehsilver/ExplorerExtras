// Settings.h - persisted user options plus the lock-free view the hot paths read.
#pragma once

#include <atomic>
#include <string>

namespace ee {

struct Settings {
    bool enabled = true;
    bool navigateUpOnDoubleClick = true;
    bool subfolderTips = true;
    // Annotate folder rows with how many items they hold.
    bool folderItemCounts = true;
    bool filePreviews = true;
    bool mediaPlayback = true;
    // Only meaningful when mediaPlayback is on: whether hovering starts
    // playback, or opens the preview paused waiting for the play button.
    bool mediaAutoPlay = true;
    // Keep a list of folders that have been open, for the tray menu to offer.
    bool rememberRecentFolders = true;
    bool runAtStartup = true;
    // Ask GitHub once a day whether a newer release is out. See host/UpdateCheck.h.
    bool checkForUpdates = true;
    // Not an option: whether the Start menu shortcut was ever made, so one
    // deleted by hand is not put back. See host/StartMenu.h.
    bool startMenuShortcutMade = false;
    // Not an option: the release last announced, so each one is announced once
    // rather than at every sign-in until it is installed.
    std::wstring updateAnnounced;
};

Settings LoadSettings();
void SaveSettings(const Settings& settings);

// Mirrors Settings for threads that must not touch the registry or disk.
// The mouse hook reads these on the input path, so they are atomics rather
// than a lock.
struct RuntimeConfig {
    std::atomic<bool> enabled{true};
    std::atomic<bool> navigateUpOnDoubleClick{true};
    std::atomic<bool> subfolderTips{true};
    std::atomic<bool> folderItemCounts{true};
    std::atomic<bool> filePreviews{true};
    std::atomic<bool> mediaPlayback{true};
    std::atomic<bool> mediaAutoPlay{true};
    std::atomic<bool> rememberRecentFolders{true};
};

RuntimeConfig& Config();
void ApplyToConfig(const Settings& settings);

}  // namespace ee
