#include "TrayHost.h"

#include <windowsx.h>

#include <cstring>
#include <cwchar>
#include <memory>
#include <string>

#include "../core/DarkMode.h"
#include "../core/ExplorerSession.h"
#include "../core/Logging.h"
#include "../core/Paths.h"
#include "../resource.h"
#include "AutoStart.h"
#include "StartMenu.h"
#include "UpdateCheck.h"

namespace ee {
namespace {

constexpr wchar_t kHostClassName[] = L"ExplorerExtras.Host";
constexpr wchar_t kAppTitle[] = L"Explorer Extras";
constexpr UINT kTrayCallbackMessage = WM_APP + 10;
constexpr UINT kUpdateAvailableMessage = WM_APP + 11;
constexpr UINT_PTR kDiagnosticsTimerId = 1;
constexpr UINT_PTR kUpdateTimerId = 2;

// A minute in, not at once: at sign-in the network may not be up yet, and
// everything else starting then has a better claim on it.
constexpr UINT kFirstUpdateCheckMs = 60 * 1000;
constexpr UINT kUpdateCheckEveryMs = 24 * 60 * 60 * 1000;
// Switched on by hand, someone is waiting to see whether it works.
constexpr UINT kUpdateCheckWhenAskedMs = 1000;

// A dozen is a menu; more is a list that wants searching instead.
constexpr size_t kMaxRecentShown = 12;
constexpr UINT kDiagnosticsDelayMs = 3000;

// A replacement that hangs again this soon is not going to be fixed by one
// more, and restarting in a loop is worse than staying hung.
constexpr ULONGLONG kRestartQuietMs = 10 * 60 * 1000;
constexpr UINT kExitStuck = 3;

}  // namespace

bool TrayHost::Start(HINSTANCE instance, bool replacement) {
    instance_ = instance;
    replacement_ = replacement;
    started_at_ = GetTickCount64();

    settings_ = LoadSettings();
    ApplyToConfig(settings_);
    Recents().Load();

    ReconcileAutoStart();
    const bool shortcut =
        EnsureStartMenuShortcut(AutoStartStatus().temporary, settings_.startMenuShortcutMade);
    if (shortcut != settings_.startMenuShortcutMade) {
        settings_.startMenuShortcutMade = shortcut;
        SaveSettings(settings_);
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &TrayHost::WndProc;
    wc.hInstance = instance;
    wc.lpszClassName = kHostClassName;
    RegisterClassExW(&wc);

    // A real top-level window rather than HWND_MESSAGE: message-only windows do
    // not receive the TaskbarCreated broadcast, so the icon could never be
    // restored after Explorer restarts.
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClassName, kAppTitle, WS_POPUP, 0, 0, 0, 0,
                              nullptr, nullptr, instance, this);
    if (!window_) {
        EE_ERR(L"failed to create host window, gle=%lu", GetLastError());
        return false;
    }

    taskbar_created_message_ = RegisterWindowMessageW(L"TaskbarCreated");

    if (!worker_.Start()) return false;
    if (!hook_.Install(worker_.MessageWindow(), kMsgGesture)) return false;
    // Dormant until a tip is showing; see KeyboardCaptureEnabled().
    keyboard_hook_.Install(worker_.MessageWindow(), kMsgKey);

    AddTrayIcon();
    ScheduleUpdateCheck(kFirstUpdateCheckMs);

    // Both threads that matter: this one, which carries the hooks and the tray,
    // and the worker, which carries everything that talks to Explorer.
    watchdog_.Start({{L"main", window_}, {L"worker", worker_.MessageWindow()}},
                    [this](const wchar_t* thread_name) { RestartAfterHang(thread_name); });

    EE_INFO(L"host started (enabled=%d, navigateUp=%d, autoStart=%d)", settings_.enabled ? 1 : 0,
            settings_.navigateUpOnDoubleClick ? 1 : 0, settings_.runAtStartup ? 1 : 0);
    return true;
}

void TrayHost::Stop() {
    // First, so that waiting for the worker below is not taken for a hang.
    watchdog_.Stop();
    keyboard_hook_.Uninstall();
    hook_.Uninstall();
    worker_.Stop();
    RemoveTrayIcon();
    if (window_) {
        DestroyWindow(window_);
        window_ = nullptr;
    }
}

void TrayHost::RestartAfterHang(const wchar_t* thread_name) {
    if (replacement_ && GetTickCount64() - started_at_ < kRestartQuietMs) {
        EE_WARN(L"watchdog: not restarting - this copy is itself a restart, and only %llu s old",
                (GetTickCount64() - started_at_) / 1000);
        return;
    }

    // Nothing here needs the stuck thread, and nothing is logged: the log's
    // lock may be exactly what it is stuck holding. The copy that takes over
    // says what happened, and the report above says where.
    std::wstring command = L"\"" + ExecutablePath() + L"\" --replace " +
                           std::to_wstring(GetCurrentProcessId()) + L" --stuck " + thread_name;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(ExecutablePath().c_str(), command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &startup, &process)) {
        return;  // then Windows closes us in its own time, as it always did
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);

    // Explorer keeps a dead process's icon until the pointer happens across it.
    if (icon_added_) Shell_NotifyIconW(NIM_DELETE, &icon_);
    TerminateProcess(GetCurrentProcess(), kExitStuck);
}

int TrayHost::RunMessageLoop() {
    MSG msg;
    BOOL result;
    while ((result = GetMessageW(&msg, nullptr, 0, 0)) != 0) {
        if (result == -1) return 1;
        // The settings window is a window of controls rather than a dialog, so
        // Tab, the arrow keys, Space and Escape only work if it is offered the
        // message first.
        const HWND settings = settings_window_.Window();
        if (settings && IsDialogMessageW(settings, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void TrayHost::AddTrayIcon() {
    icon_ = {};
    icon_.cbSize = sizeof(icon_);
    icon_.hWnd = window_;
    icon_.uID = 1;
    icon_.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    icon_.uCallbackMessage = kTrayCallbackMessage;
    icon_.hIcon = LoadIconW(instance_, MAKEINTRESOURCEW(IDI_APPICON));
    if (!icon_.hIcon) icon_.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(icon_.szTip, kAppTitle);

    if (!Shell_NotifyIconW(NIM_ADD, &icon_)) {
        EE_WARN(L"Shell_NotifyIcon(NIM_ADD) failed, gle=%lu", GetLastError());
        return;
    }
    icon_.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &icon_);
    icon_added_ = true;
}

void TrayHost::RemoveTrayIcon() {
    if (!icon_added_) return;
    Shell_NotifyIconW(NIM_DELETE, &icon_);
    icon_added_ = false;
}

void TrayHost::ShowBalloon(const wchar_t* title, const wchar_t* text) {
    if (!icon_added_) return;
    balloon_is_update_ = false;
    NOTIFYICONDATAW balloon = icon_;
    balloon.uFlags = NIF_INFO;
    balloon.dwInfoFlags = NIIF_INFO;
    wcscpy_s(balloon.szInfoTitle, title);
    wcscpy_s(balloon.szInfo, text);
    Shell_NotifyIconW(NIM_MODIFY, &balloon);
}

void TrayHost::ScheduleUpdateCheck(UINT first_in_ms) {
    if (settings_.checkForUpdates) {
        SetTimer(window_, kUpdateTimerId, first_in_ms, nullptr);
    } else {
        KillTimer(window_, kUpdateTimerId);
        update_tag_.clear();
        ShowUpdateNote();
    }
}

void TrayHost::OnUpdateAvailable(const std::wstring& tag) {
    if (!settings_.checkForUpdates) return;  // switched off while it was asking
    update_tag_ = tag;
    ShowUpdateNote();

    // Once per release. The tray menu and the settings window go on saying so
    // until it is installed; the balloon does not come back at every sign-in.
    if (settings_.updateAnnounced == tag) {
        EE_INFO(L"update: %s was announced before; the tray menu still offers it", tag.c_str());
        return;
    }
    EE_INFO(L"update: announcing %s", tag.c_str());
    const std::wstring title = L"Explorer Extras " + tag + L" is available";
    ShowBalloon(title.c_str(), L"Click here to open the download page.");
    balloon_is_update_ = true;
    settings_.updateAnnounced = tag;
    SaveSettings(settings_);
}

void TrayHost::ShowUpdateNote() {
    settings_window_.SetNote(
        IDM_CHECK_UPDATES,
        update_tag_.empty()
            ? std::wstring()
            : update_tag_ + L" is available. The tray menu opens its download page.");
}

void TrayHost::ShowContextMenu() {
    POINT cursor{};
    GetCursorPos(&cursor);

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    // Deliberately short. Everything that is a preference lives in the settings
    // window now; what is left is the master switch, the folders you might want
    // back, and the two ways out - and, when there is one, a newer release.
    if (!update_tag_.empty()) {
        const std::wstring text = L"Download " + update_tag_ + L"...";
        AppendMenuW(menu, MF_STRING, IDM_OPEN_UPDATE, text.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(menu, MF_STRING | (settings_.enabled ? MF_CHECKED : MF_UNCHECKED), IDM_ENABLED,
                L"Enabled");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendRecentMenu(menu);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_SETTINGS, L"Settings");
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit");

    // A menu shown from a tray icon renders light unless the process says
    // otherwise, which looks wrong beside every other menu on a dark desktop.
    ApplyPreferredMenuTheme();
    AllowDarkModeForWindow(window_);

    // Required so the menu dismisses when the user clicks elsewhere.
    SetForegroundWindow(window_);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, window_, nullptr);
    PostMessageW(window_, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void TrayHost::AppendRecentMenu(HMENU menu) {
    recent_.clear();
    if (!settings_.rememberRecentFolders) {
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Recent folders (off)");
        return;
    }

    // Built fresh each time the menu opens. Enumerating what is open is a
    // cross-process call, but this is a menu the user asked for by hand.
    recent_ = Recents().List(OpenFolders(), kMaxRecentShown);

    const HMENU submenu = CreatePopupMenu();
    if (!submenu) return;

    if (recent_.empty()) {
        // "Nothing yet" is a lie when the list is full and every one of them is
        // on screen, which is exactly the state after a busy morning.
        const bool anything_remembered = !Recents().List({}, 1).empty();
        AppendMenuW(submenu, MF_STRING | MF_GRAYED, 0,
                    anything_remembered ? L"All of them are open" : L"Nothing yet");
    } else {
        for (size_t i = 0; i < recent_.size(); ++i) {
            // Name first, then where it lives, right aligned: the same shape
            // as a menu with shortcut keys, and it reads as one column of
            // names rather than a wall of paths.
            std::wstring text = recent_[i].display;
            if (!recent_[i].context.empty()) text += L"\t" + recent_[i].context;
            AppendMenuW(submenu, MF_STRING, IDM_RECENT_FIRST + static_cast<UINT>(i), text.c_str());
        }
    }
    // Nothing else in here: forgetting the list and turning it off are both
    // settings, and this submenu is for going somewhere.

    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(submenu),
                L"Recent folders\tCtrl: open in this tab");
}

// The saved preference is what someone asked for; the registry is what Windows
// will actually do. They come apart on their own - this app is a single file
// that people move, and the Run entry keeps pointing at where it used to be -
// so they are compared on every start rather than only when the switch is
// touched.
void TrayHost::ReconcileAutoStart() {
    const AutoStartState startup = AutoStartStatus();
    EE_INFO(L"auto-start: want=%d registered=%d pointsHere=%d blocked=%d temp=%d entry='%s'",
            settings_.runAtStartup ? 1 : 0, startup.registered ? 1 : 0, startup.points_here ? 1 : 0,
            startup.blocked ? 1 : 0, startup.temporary ? 1 : 0, startup.command.c_str());

    if (settings_.runAtStartup && !(startup.registered && startup.points_here)) {
        // Either it was never written, or this executable has moved since.
        if (startup.registered) {
            EE_WARN(L"the startup entry named another copy; repointing it at this one");
        }
        SetAutoStartEnabled(true);
    } else if (!settings_.runAtStartup && startup.registered) {
        SetAutoStartEnabled(false);
    }

    // Windows' own switch is left exactly as it is: turning it off is a
    // decision, and undoing that silently would be worse than not starting.
    // It is only said out loud, in the one place that can act on it.
    UpdateStartupNote();
}

// The two ways a startup that says it is on will not happen, in the order they
// need fixing: a copy that is about to be deleted cannot be rescued by any
// amount of registry.
void TrayHost::UpdateStartupNote() {
    const AutoStartState startup = AutoStartStatus();
    std::wstring note;
    if (startup.temporary) {
        EE_WARN(L"running from a temporary folder; the startup entry will not survive it");
        note = L"Running from a temporary folder. Move the app somewhere permanent first.";
    } else if (settings_.runAtStartup && startup.blocked) {
        EE_WARN(L"Windows is blocking this in Startup apps; it will not start at sign-in");
        note = L"Windows is blocking this in Startup apps. Switch it off and on to allow it.";
    }
    settings_window_.SetNote(IDM_RUN_AT_STARTUP, note);
}

void TrayHost::ShowSettings() {
    // The state can have changed behind our back since the last look - someone
    // may have been in Startup apps a minute ago.
    UpdateStartupNote();
    settings_window_.Show(instance_, window_, &settings_);
}

void TrayHost::PersistAndApply() {
    SaveSettings(settings_);
    ApplyToConfig(settings_);
    // Whichever surface made the change, the other one should not be showing
    // the old answer.
    settings_window_.Refresh();
}

void TrayHost::OnCommand(UINT id) {

    if (id >= IDM_RECENT_FIRST && id <= IDM_RECENT_LAST) {
        const size_t index = id - IDM_RECENT_FIRST;
        if (index >= recent_.size()) return;
        // Ctrl means "go there in the tab I am in" rather than opening a
        // window - the closest thing to reopening a tab that works from out
        // here, since the shell will not hand out its new-tab verb.
        const bool in_front_tab = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        PostMessageW(worker_.MessageWindow(), kMsgOpenFolder, in_front_tab ? 1 : 0,
                     reinterpret_cast<LPARAM>(new std::wstring(recent_[index].path)));
        return;
    }

    switch (id) {
        case IDM_ENABLED:
            settings_.enabled = !settings_.enabled;
            PersistAndApply();
            break;

        case IDM_NAVIGATE_UP:
            settings_.navigateUpOnDoubleClick = !settings_.navigateUpOnDoubleClick;
            PersistAndApply();
            break;

        case IDM_SUBFOLDER_TIPS:
            settings_.subfolderTips = !settings_.subfolderTips;
            PersistAndApply();
            break;

        case IDM_FOLDER_COUNTS:
            settings_.folderItemCounts = !settings_.folderItemCounts;
            PersistAndApply();
            break;

        case IDM_FILE_PREVIEWS:
            settings_.filePreviews = !settings_.filePreviews;
            PersistAndApply();
            break;

        case IDM_MEDIA_PLAYBACK:
            settings_.mediaPlayback = !settings_.mediaPlayback;
            PersistAndApply();
            break;

        case IDM_RUN_AT_STARTUP:
            settings_.runAtStartup = !settings_.runAtStartup;
            SetAutoStartEnabled(settings_.runAtStartup);
            // Asking for it by hand is also the one thing that may undo the
            // Startup apps switch: this time it was requested.
            if (settings_.runAtStartup) ClearStartupBlock();
            UpdateStartupNote();
            PersistAndApply();
            break;

        case IDM_CHECK_UPDATES:
            settings_.checkForUpdates = !settings_.checkForUpdates;
            ScheduleUpdateCheck(kUpdateCheckWhenAskedMs);
            PersistAndApply();
            break;

        case IDM_OPEN_UPDATE:
            if (!update_tag_.empty()) {
                ShellExecuteW(window_, L"open", ReleasePage(update_tag_).c_str(), nullptr, nullptr,
                              SW_SHOWNORMAL);
            }
            break;

        case IDM_OPEN_LOG: {
            const std::wstring& path = log::FilePath();
            if (path.empty()) break;
            // Reveal the file rather than opening it in an editor. Opening it
            // relies on whatever handles .log, and a broken handler cannot be
            // detected: ShellExecute reports success (>32) even when the app
            // fails to start. Revealing it only needs Explorer, and lets the
            // user open it with whatever they actually have.
            const std::wstring args = L"/select,\"" + path + L"\"";
            ShellExecuteW(window_, nullptr, L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
            break;
        }

        case IDM_MEDIA_AUTOPLAY:
            settings_.mediaAutoPlay = !settings_.mediaAutoPlay;
            PersistAndApply();
            break;

        case IDM_RESET_PREVIEWS:
            PostMessageW(worker_.MessageWindow(), kMsgResetPreview, 0, 0);
            ShowBalloon(kAppTitle, L"File previews reset. The next preview starts fresh.");
            break;

        case IDM_COPY_LOG_PATH: {
            // Guaranteed fallback: revealing the file depends on the shell
            // being able to resolve the folder, and the clipboard does not.
            const std::wstring& path = log::FilePath();
            if (path.empty() || !OpenClipboard(window_)) break;
            EmptyClipboard();
            const size_t bytes = (path.size() + 1) * sizeof(wchar_t);
            if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                if (void* target = GlobalLock(memory)) {
                    memcpy(target, path.c_str(), bytes);
                    GlobalUnlock(memory);
                    if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
                } else {
                    GlobalFree(memory);
                }
            }
            CloseClipboard();
            ShowBalloon(kAppTitle, L"Log path copied to the clipboard.");
            break;
        }

        case IDM_DIAGNOSTICS:
            ShowBalloon(kAppTitle, L"Move the pointer over Explorer. Capturing in 3 seconds.");
            SetTimer(window_, kDiagnosticsTimerId, kDiagnosticsDelayMs, nullptr);
            break;

        case IDM_REMEMBER_RECENT:
            settings_.rememberRecentFolders = !settings_.rememberRecentFolders;
            PersistAndApply();
            break;

        case IDM_CLEAR_RECENT:
            Recents().Clear();
            Recents().Save();
            break;

        case IDM_SETTINGS:
            ShowSettings();
            break;

        case IDM_EXIT:
            DestroyWindow(window_);
            window_ = nullptr;
            break;

        default:
            break;
    }
}

LRESULT CALLBACK TrayHost::WndProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(create->lpCreateParams));
        return DefWindowProcW(window, message, wparam, lparam);
    }

    auto* self = reinterpret_cast<TrayHost*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, message, wparam, lparam);

    if (message == self->taskbar_created_message_ && self->taskbar_created_message_ != 0) {
        self->icon_added_ = false;
        self->AddTrayIcon();
        return 0;
    }

    switch (message) {
        case kTrayCallbackMessage:
            // With NOTIFYICON_VERSION_4 the event id arrives in the low word.
            switch (LOWORD(lparam)) {
                // One right-click produces three notifications - button down,
                // button up, then WM_CONTEXTMENU - and answering two of them
                // showed the menu twice. The second TrackPopupMenu waited in
                // the queue while the first was up, so the menu reappeared the
                // instant a command was chosen and the first one closed: it
                // read as a menu that would not go away.
                //
                // WM_CONTEXTMENU alone is the one to answer. Version 4 sends it
                // for the keyboard's menu key as well, so nothing is lost.
                case WM_CONTEXTMENU:
                    self->ShowContextMenu();
                    return 0;

                // A left click on a tray icon is expected to open the thing.
                case NIN_SELECT:
                case NIN_KEYSELECT:
                    self->ShowSettings();
                    return 0;

                case NIN_BALLOONUSERCLICK:
                    if (self->balloon_is_update_) self->OnCommand(IDM_OPEN_UPDATE);
                    return 0;

                default:
                    return 0;
            }

        case kUpdateAvailableMessage: {
            const std::unique_ptr<std::wstring> tag(reinterpret_cast<std::wstring*>(lparam));
            if (tag) self->OnUpdateAvailable(*tag);
            return 0;
        }

        case WM_COMMAND:
            self->OnCommand(LOWORD(wparam));
            return 0;

        case WM_TIMER:
            if (wparam == kDiagnosticsTimerId) {
                KillTimer(window, kDiagnosticsTimerId);
                POINT cursor{};
                GetCursorPos(&cursor);
                self->worker_.RequestDiagnostics(cursor);
                self->ShowBalloon(kAppTitle, L"Captured. See the log file.");
            } else if (wparam == kUpdateTimerId) {
                // Re-armed first, so the next one is a day from now however
                // long this one takes.
                SetTimer(window, kUpdateTimerId, kUpdateCheckEveryMs, nullptr);
                CheckForUpdateAsync(window, kUpdateAvailableMessage);
            }
            return 0;

        case WM_DESTROY:
            self->RemoveTrayIcon();
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(window, message, wparam, lparam);
    }
}

}  // namespace ee
