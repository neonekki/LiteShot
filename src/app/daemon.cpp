#include "app/daemon.h"
#include "app/hotkey.h"
#include "app/settings_ui.h"
#include <strsafe.h>
#include "resource_ids.h"
#include "common/log.h"
#include "common/paths.h"
#include "common/settings.h"

static const wchar_t kDaemonMutex[] = L"Local\\LiteShotDaemon";
static const wchar_t kDaemonClass[] = L"LiteShot.Daemon";
static const wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t kRunValue[] = L"LiteShot";

static const UINT_PTR kReloadTimerId = 1;
static const UINT_PTR kTrimTimerId = 2;
static const UINT kMsgReload = WM_APP + 1;
static const UINT kMsgOpenUi = WM_APP + 2;
static const UINT kMsgCapture = WM_APP + 3;

struct DaemonState {
    HWND hwnd;
    const wchar_t* settingsOverride;
    Settings settings;
    HotkeySpec armedSpec;
    bool armedTakeover;
    bool capturing;
    FILETIME settingsMtime;
    bool haveMtime;
    wchar_t lastErrorHotkey[64];
};

static DaemonState g_d;

static void TrimWorkingSet()
{
    SetProcessWorkingSetSizeEx(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1, 0);
}

static bool ReadSettingsMtime(FILETIME* out)
{
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (!GetFileAttributesExW(PathSettingsFile(), GetFileExInfoStandard, &data)) return false;
    *out = data.ftLastWriteTime;
    return true;
}

bool EnsureSettingsFile()
{
    if (GetFileAttributesW(PathSettingsFile()) != INVALID_FILE_ATTRIBUTES) return true;
    if (!CreateDirectoryW(PathSettingsDir(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        if (!PathEnsureDir(PathSettingsDir())) return false;
    }
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_DEFAULT_SETTINGS), RT_RCDATA);
    HGLOBAL loaded = res ? LoadResource(nullptr, res) : nullptr;
    const void* data = loaded ? LockResource(loaded) : nullptr;
    DWORD size = res ? SizeofResource(nullptr, res) : 0;
    if (!data || !size) return false;

    HANDLE f = CreateFileW(PathSettingsFile(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_EXISTS;
    DWORD written = 0;
    BOOL ok = WriteFile(f, data, size, &written, nullptr);
    CloseHandle(f);
    return ok && written == size;
}

static void DisarmHotkey()
{
    HotkeyDisarm(g_d.hwnd);
}

static void ReportHotkeyConflict(const wchar_t* hotkeyText, HotkeyArmResult res)
{
    if (!lstrcmpiW(g_d.lastErrorHotkey, hotkeyText)) return;
    lstrcpynW(g_d.lastErrorHotkey, hotkeyText, ARRAYSIZE(g_d.lastErrorHotkey));

    wchar_t msg[512];
    if (res == HK_ARM_TAKEN) {
        StringCchPrintfW(msg, ARRAYSIZE(msg),
                         L"%s is already used by Windows or another app. Enable 'Override Windows shortcuts' "
                         L"or pick an unused shortcut in LiteShot Settings.",
                         hotkeyText);
    } else {
        StringCchPrintfW(msg, ARRAYSIZE(msg), L"Could not install fallback keyboard hook for %s.", hotkeyText);
    }
    LogError(L"HotkeyArm(%s) failed (result %d)", hotkeyText, (int)res);
    MessageBoxW(nullptr, msg, L"LiteShot", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND);
}

static void LoadAndApply()
{
    EnsureSettingsFile();
    g_d.haveMtime = ReadSettingsMtime(&g_d.settingsMtime);

    Settings s;
    SettingsDefaults(&s);
    IniDoc doc;
    IniInit(&doc);
    SettingsReport rep = {};
    if (IniLoadFile(&doc, PathSettingsFile()) == INI_OK) SettingsLoad(&s, &doc, &rep);
    IniFree(&doc);

    g_d.settings = s;
    LogSetLevel(s.logLevel);
    if (rep.invalidCount > 0) LogError(L"invalid setting in settings.ini: %s (%d total)", rep.firstInvalid, rep.invalidCount);

    if (!s.enabled) {
        DisarmHotkey();
        LogDebug(L"daemon: disabled in settings.ini");
        SettingsUiRefreshStatus();
        return;
    }

    if (HotkeyIsArmed() && g_d.armedSpec.mods == s.hotkey.mods && g_d.armedSpec.vk == s.hotkey.vk &&
        g_d.armedTakeover == s.takeoverWindowsHandler) {
        SettingsUiRefreshStatus();
        return;
    }

    DWORD err = 0;
    HotkeyArmResult r = HotkeyArm(g_d.hwnd, &s.hotkey, s.takeoverWindowsHandler, &err);
    if (r == HK_ARM_OK) {
        g_d.armedSpec = s.hotkey;
        g_d.armedTakeover = s.takeoverWindowsHandler;
        g_d.lastErrorHotkey[0] = 0;
        LogDebug(L"daemon: armed %s via %s", s.hotkeyText, HotkeyMethodLabel());
    } else {
        LogError(L"daemon: HotkeyArm(%s) failed (res=%d, err=%lu)", s.hotkeyText, (int)r, (unsigned long)err);
        ReportHotkeyConflict(s.hotkeyText, r);
    }
    SettingsUiRefreshStatus();
}

static void TriggerCapture()
{
    if (g_d.capturing) return;
    g_d.capturing = true;
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    RunCapture(t0.QuadPart);
    g_d.capturing = false;
    TrimWorkingSet();
    DaemonScheduleTrim();
}

static LRESULT CALLBACK DaemonWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_HOTKEY:
        if (wp == LITESHOT_HOTKEY_ID) TriggerCapture();
        return 0;
    case WM_LITESHOT_TRIGGER:
        TriggerCapture();
        return 0;
    case kMsgCapture:
        TriggerCapture();
        return 0;
    case kMsgOpenUi:
        SettingsUiOpen(g_d.settingsOverride);
        return 0;
    case kMsgReload:
        LoadAndApply();
        TrimWorkingSet();
        return 0;
    case WM_TIMER:
        if (wp == kReloadTimerId) {
            KillTimer(hwnd, kReloadTimerId);
            FILETIME now = {};
            if (ReadSettingsMtime(&now) &&
                (!g_d.haveMtime || now.dwLowDateTime != g_d.settingsMtime.dwLowDateTime ||
                 now.dwHighDateTime != g_d.settingsMtime.dwHighDateTime)) {
                LoadAndApply();
                TrimWorkingSet();
            }
        } else if (wp == kTrimTimerId) {
            KillTimer(hwnd, kTrimTimerId);
            TrimWorkingSet();
        }
        return 0;
    case WM_CLOSE:
        SettingsUiClose();
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        DisarmHotkey();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int DaemonRun(const wchar_t* settingsOverride, bool openUi)
{
    HANDLE single = CreateMutexW(nullptr, FALSE, kDaemonMutex);
    if (!single) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(single);
        if (openUi) DaemonSendOpenUi();
        return 0;
    }

    ZeroMemory(&g_d, sizeof(g_d));
    g_d.settingsOverride = settingsOverride;

    WNDCLASSW wc = {};
    wc.lpfnWndProc = DaemonWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kDaemonClass;
    RegisterClassW(&wc);

    // Message-only window: zero taskbar/tray presence, zero top-level broadcasts.
    g_d.hwnd = CreateWindowExW(0, kDaemonClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (!g_d.hwnd) {
        CloseHandle(single);
        return 1;
    }

    LoadAndApply();
    if (openUi) SettingsUiOpen(settingsOverride);

    // Watch the settings directory for external edits to settings.ini (0% CPU, kernel-driven).
    HANDLE dirWatch = FindFirstChangeNotificationW(PathSettingsDir(), FALSE,
                                                   FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
    if (dirWatch == INVALID_HANDLE_VALUE) dirWatch = nullptr;

    if (!openUi) TrimWorkingSet();

    bool running = true;
    while (running) {
        DWORD count = dirWatch ? 1 : 0;
        DWORD wait = MsgWaitForMultipleObjectsEx(count, dirWatch ? &dirWatch : nullptr, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (wait == WAIT_OBJECT_0 + count) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    running = false;
                    break;
                }
                if (SettingsUiPreTranslate(&msg)) continue;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        } else if (dirWatch && wait == WAIT_OBJECT_0) {
            SetTimer(g_d.hwnd, kReloadTimerId, 150, nullptr);
            if (!FindNextChangeNotification(dirWatch)) {
                FindCloseChangeNotification(dirWatch);
                dirWatch = nullptr;
            }
        } else {
            break;
        }
    }

    SettingsUiClose();
    if (dirWatch) FindCloseChangeNotification(dirWatch);
    CloseHandle(single);
    return 0;
}

bool DaemonIsRunning()
{
    return FindWindowExW(HWND_MESSAGE, nullptr, kDaemonClass, nullptr) != nullptr;
}

int DaemonSendQuit()
{
    HWND hwnd = FindWindowExW(HWND_MESSAGE, nullptr, kDaemonClass, nullptr);
    if (!hwnd) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE proc = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
    if (proc) {
        WaitForSingleObject(proc, 3000);
        CloseHandle(proc);
    }
    return 0;
}

int DaemonSendReload()
{
    HWND hwnd = FindWindowExW(HWND_MESSAGE, nullptr, kDaemonClass, nullptr);
    if (!hwnd) return 1;
    PostMessageW(hwnd, kMsgReload, 0, 0);
    return 0;
}

int DaemonSendOpenUi()
{
    HWND hwnd = FindWindowExW(HWND_MESSAGE, nullptr, kDaemonClass, nullptr);
    if (!hwnd) return 1;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid) AllowSetForegroundWindow(pid);
    PostMessageW(hwnd, kMsgOpenUi, 0, 0);
    return 0;
}

int DaemonSendCapture()
{
    HWND hwnd = FindWindowExW(HWND_MESSAGE, nullptr, kDaemonClass, nullptr);
    if (!hwnd) return 1;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid) AllowSetForegroundWindow(pid);
    PostMessageW(hwnd, kMsgCapture, 0, 0);
    return 0;
}

int DaemonSetStartup(bool enable)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
                        nullptr, &key, nullptr) != ERROR_SUCCESS)
        return 1;
    bool ok = false;
    if (enable) {
        wchar_t exe[MAX_PATH];
        DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            wchar_t val[MAX_PATH + 32];
            StringCchPrintfW(val, ARRAYSIZE(val), L"\"%s\" --background", exe);
            ok = RegSetValueExW(key, kRunValue, 0, REG_SZ, (const BYTE*)val,
                                (DWORD)((lstrlenW(val) + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
        }
    } else {
        LSTATUS st = RegDeleteValueW(key, kRunValue);
        ok = st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND;
    }
    RegCloseKey(key);
    return ok ? 0 : 1;
}

bool DaemonIsStartupEnabled()
{
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void DaemonNotifyReload()
{
    if (g_d.hwnd) PostMessageW(g_d.hwnd, kMsgReload, 0, 0);
}

void DaemonNotifyCapture()
{
    if (g_d.hwnd) PostMessageW(g_d.hwnd, kMsgCapture, 0, 0);
}

void DaemonNotifyQuit()
{
    if (g_d.hwnd) PostMessageW(g_d.hwnd, WM_CLOSE, 0, 0);
}

void DaemonScheduleTrim()
{
    if (g_d.hwnd) SetTimer(g_d.hwnd, kTrimTimerId, 500, nullptr);
}

bool DaemonGetActiveHotkey(wchar_t* out, int cch)
{
    if (!HotkeyIsArmed()) {
        if (cch > 0) out[0] = 0;
        return false;
    }
    lstrcpynW(out, g_d.settings.hotkeyText, cch);
    return true;
}

const wchar_t* DaemonGetHotkeyMethod()
{
    return HotkeyMethodLabel();
}
