// LiteShot.exe: standalone, trayless, zero-hook screenshot tool.
//
// Two modes in one binary:
//   LiteShot.exe                  tiny trayless resident hotkey listener (pure kernel RegisterHotKey)
//   LiteShot.exe --capture        on-demand capture process: freeze, overlay, annotate, copy/save, exit
//
// Additional CLI commands:
//   --t0 <qpc>                    QueryPerformanceCounter at hotkey press (latency logging)
//   --settings <path>             use an alternate settings.ini (development and tests)
//   --open-settings               open settings.ini in the default editor
//   --reload                      reload settings.ini in the running background listener
//   --startup on|off              add/remove LiteShot from Windows sign-in startup
//   --quit / --exit               stop the running background listener
//   --help / -h                   show usage
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <psapi.h>
#include <stdlib.h>
#include "app/daemon.h"
#include "app/overlay.h"
#include "app/saveas.h"
#include "tools/render.h"
#include "common/log.h"
#include "common/paths.h"
#include "common/settings.h"
#include "core/capture.h"
#include "core/finish.h"
#include "core/filename.h"
#include "core/winlist.h"

static Settings g_settings;
static bool g_overlayOpen;

static unsigned Ms(long long from, long long to, long long freq)
{
    return from && to > from ? (unsigned)((to - from) * 1000 / freq) : 0;
}

static void ShowError(const wchar_t* title, const wchar_t* text)
{
    LogError(L"%s: %s", title, text);
    MessageBoxW(g_overlayOpen ? OverlayOwnerWindow() : nullptr, text, title,
                MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);
}

void NotifyUser(const wchar_t* title, const wchar_t* fmt, ...)
{
    wchar_t text[1025];
    va_list a;
    va_start(a, fmt);
    wvsprintfW(text, fmt, a);
    va_end(a);
    ShowError(title, text);
}

const wchar_t* ErrorText(DWORD error)
{
    static wchar_t text[256];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, error, 0, text, ARRAYSIZE(text), nullptr);
    while (n && text[n - 1] <= L' ') text[--n] = 0;
    if (!n) wsprintfW(text, L"Error 0x%08lX.", error);
    return text;
}

static const wchar_t* ModeName(int mode)
{
    return mode == MODE_WINDOW ? L"window" : mode == MODE_FULLSCREEN ? L"fullscreen" : L"region";
}

struct AppState {
    int lastMode;
    DWORD customColor;
    wchar_t saveAsFolder[MAX_PATH];
    TextStyle text;
};

static bool SameText(const TextStyle& a, const TextStyle& b)
{
    return !lstrcmpW(a.face, b.face) && a.size == b.size && a.bold == b.bold && a.italic == b.italic &&
           a.underline == b.underline;
}
static const DWORD kDefaultCustomColor = 0xFFFFFF;

static AppState LoadState()
{
    AppState st = {};
    st.lastMode = -1;
    st.customColor = kDefaultCustomColor;
    IniDoc doc;
    IniInit(&doc);
    wchar_t v[32];
    if (IniLoadFile(&doc, PathStateFile()) == INI_OK) {
        if (IniGet(&doc, L"capture", L"last_mode", v, 32))
            for (int m = MODE_REGION; m <= MODE_FULLSCREEN; m++)
                if (!lstrcmpiW(v, ModeName(m))) st.lastMode = m;
        COLORREF c;
        if (IniGet(&doc, L"annotation", L"custom_color", v, 32) && ParseHexColor(v, &c)) st.customColor = c;
        IniGet(&doc, L"saving", L"last_save_as_folder", st.saveAsFolder, MAX_PATH);
        IniGet(&doc, L"annotation", L"text_font", st.text.face, LF_FACESIZE);
        if (IniGet(&doc, L"annotation", L"text_size", v, 32)) st.text.size = _wtoi(v);
        if (IniGet(&doc, L"annotation", L"text_bold", v, 32)) st.text.bold = !lstrcmpiW(v, L"true");
        if (IniGet(&doc, L"annotation", L"text_italic", v, 32)) st.text.italic = !lstrcmpiW(v, L"true");
        if (IniGet(&doc, L"annotation", L"text_underline", v, 32)) st.text.underline = !lstrcmpiW(v, L"true");
    }
    IniFree(&doc);
    return st;
}

static void SaveState(const AppState& old, const AppState& now)
{
    bool folderChanged = lstrcmpW(old.saveAsFolder, now.saveAsFolder) != 0;
    bool textChanged = !SameText(old.text, now.text);
    if (old.lastMode == now.lastMode && old.customColor == now.customColor && !folderChanged && !textChanged) return;
    IniDoc doc;
    IniInit(&doc);
    IniLoadFile(&doc, PathStateFile());
    bool ok = true;
    if (now.lastMode >= 0 && now.lastMode != old.lastMode)
        ok = IniSet(&doc, L"capture", L"last_mode", ModeName(now.lastMode));
    if (ok && now.customColor != old.customColor) {
        wchar_t hex[8];
        wsprintfW(hex, L"#%06X", now.customColor & 0xFFFFFF);
        ok = IniSet(&doc, L"annotation", L"custom_color", hex);
    }
    if (ok && folderChanged) ok = IniSet(&doc, L"saving", L"last_save_as_folder", now.saveAsFolder);
    if (ok && textChanged) {
        wchar_t size[12];
        wsprintfW(size, L"%d", now.text.size);
        ok = IniSet(&doc, L"annotation", L"text_font", now.text.face) && IniSet(&doc, L"annotation", L"text_size", size) &&
             IniSet(&doc, L"annotation", L"text_bold", now.text.bold ? L"true" : L"false") &&
             IniSet(&doc, L"annotation", L"text_italic", now.text.italic ? L"true" : L"false") &&
             IniSet(&doc, L"annotation", L"text_underline", now.text.underline ? L"true" : L"false");
    }
    if (!ok || !IniSaveFile(&doc, PathStateFile(), false)) LogError(L"could not write %s", PathStateFile());
    IniFree(&doc);
}

static void ShowInFolder(const wchar_t* path)
{
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path);
    HRESULT hr = pidl ? SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0) : E_FAIL;
    if (pidl) ILFree(pidl);
    if (FAILED(hr)) LogError(L"could not open the folder of %s (0x%08lX)", path, (unsigned long)hr);
    if (SUCCEEDED(co)) CoUninitialize();
}

static void PlayDoneSound(bool wait)
{
    typedef BOOL(WINAPI * PlaySoundFn)(LPCWSTR, HMODULE, DWORD);
    static PlaySoundFn play;
    if (!play) {
        HMODULE winmm = LoadLibraryExW(L"winmm.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        play = winmm ? (PlaySoundFn)(void*)GetProcAddress(winmm, "PlaySoundW") : nullptr;
        if (!play) {
            LogError(L"play_sound: winmm.dll is not available");
            return;
        }
    }
    const DWORD kAlias = 0x00010000, kAsync = 0x0001, kNoDefault = 0x0002;
    play(L"SystemNotification", nullptr, kAlias | kNoDefault | (wait ? 0 : kAsync));
}

static void Finished(const FinishResult& r)
{
    const bool copied = r.clip == CLIP_OK, failed = FAILED(r.error);
    LogDebug(L"finished: copied %d, saved %d %s", copied, r.saved, r.path);
    if (r.saved && g_settings.openFolderAfterSave) ShowInFolder(r.path);
    const wchar_t* why = r.clip == CLIP_BUSY ? L"Another program is using the clipboard." : L"The clipboard did not take the picture.";
    if (copied && !failed) {
        if (g_settings.playSound) PlayDoneSound(!g_overlayOpen);
        return;
    }
    wchar_t text[1025];
    if (copied) {
        wsprintfW(text, L"%s\n%s", r.path, ErrorText((DWORD)r.error));
        ShowError(L"Copied, but not saved", text);
    } else if (r.saved) {
        wsprintfW(text, r.rescued ? L"%s The screenshot is in %s" : L"%s The file is %s", why, r.path);
        ShowError(L"Saved, but not copied", text);
    } else {
        wsprintfW(text, L"%s It was not saved either: %s", why, ErrorText((DWORD)r.error));
        ShowError(L"The screenshot is lost", text);
    }
}

static bool MakePicture(const MonitorFrame* frames, int count, const OverlayResult& r, Image* img)
{
    const RECT& sel = r.selection;
    const wchar_t* title = L"Screenshot not copied or saved";
    if (!FramesCrop(frames, count, sel, img)) {
        NotifyUser(title, L"There is not enough memory.");
        return false;
    }
    if (RenderShapes(r.shapes, r.shapeCount, img, POINT{ sel.left, sel.top })) return true;
    ImageFree(img);
    NotifyUser(title, L"An annotation could not be drawn, and what you hid could have been readable.");
    return false;
}

static bool Saves(OverlayAction action)
{
    return action == OVERLAY_SAVE || action == OVERLAY_SAVE_AS || g_settings.autoSave || (g_settings.onConfirm & ACTION_SAVE);
}

struct ExportCtx {
    const MonitorFrame* frames;
    int count;
    SYSTEMTIME time;
    AppState* state;
};

static bool ExportNow(OverlayAction action, const OverlayResult* now, void* p)
{
    ExportCtx* c = (ExportCtx*)p;
    WaitForSingleObject(CaptureOthers(), INFINITE);
    const Settings& s = g_settings;
    const RECT sel = now->selection;
    Image img;
    if (!MakePicture(c->frames, c->count, *now, &img)) return false;
    NameTokens tokens = { c->time, ModeName(now->mode), FramesBestMonitor(c->frames, c->count, sel) };
    if (action != OVERLAY_SAVE_AS) {
        FinishStart(&img, &s, Saves(action), nullptr, tokens, Finished);
        return false;
    }
    wchar_t folder[MAX_PATH] = L"", path[MAX_PATH];
    if (s.saveAsRememberLastFolder) lstrcpynW(folder, c->state->saveAsFolder, MAX_PATH);
    POINT center = { (sel.left + sel.right) / 2, (sel.top + sel.bottom) / 2 };
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SaveAsResult r = SaveAsDialog(OverlayWindowAt(center), s, img, tokens, folder, path);
    if (SUCCEEDED(co)) CoUninitialize();
    LogDebug(L"save as: %s", r == SAVEAS_SAVED ? L"saved" : r == SAVEAS_CANCELLED ? L"cancelled" : L"failed");
    if (r != SAVEAS_SAVED) {
        ImageFree(&img);
        return false;
    }
    if (s.saveAsRememberLastFolder) lstrcpynW(c->state->saveAsFolder, folder, MAX_PATH);
    FinishStart(&img, &s, false, path, tokens, Finished);
    return s.closeAfterSave;
}

int RunCapture(long long t0)
{
    LARGE_INTEGER tMain, freq;
    QueryPerformanceCounter(&tMain);
    QueryPerformanceFrequency(&freq);
    if (!t0) t0 = tMain.QuadPart;
    const int prevPrio = GetThreadPriority(GetCurrentThread());
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);

    HANDLE lock = CaptureLock();
    if (!lock) return 0;

    Settings& s = g_settings;
    SettingsDefaults(&s);
    IniDoc doc;
    IniInit(&doc);
    if (IniLoadFile(&doc, PathSettingsFile()) == INI_OK) {
        SettingsReport rep;
        SettingsLoad(&s, &doc, &rep);
    }
    IniFree(&doc);
    LogSetLevel(s.logLevel);

    SYSTEMTIME now;
    GetLocalTime(&now);
    static MonitorFrame frames[kMaxMonitors];
    int first;
    int count = CaptureStart(frames, kMaxMonitors, s.includeCursor, &first);
    if (count == 0) {
        CaptureUnlock(lock);
        NotifyUser(L"No screenshot", L"The screen could not be captured.");
        return 1;
    }

    static WindowItem windows[kMaxWindows];
    RECT bounds = {};
    for (int i = 0; i < count; i++) UnionRect(&bounds, &bounds, &frames[i].rc);
    int windowCount = WindowsEnumerate(windows, kMaxWindows, bounds);

    AppState state = LoadState();
    AppState current = state;
    int startMode = s.rememberLastMode && state.lastMode >= 0 ? state.lastMode : s.defaultMode;
    ExportCtx ctx = { frames, count, now, &current };
    OverlayInput oin = { frames, count, windows, windowCount, &s, startMode, state.customColor, ExportNow, &ctx, state.text };
    if (oin.textStyle.size <= 0) oin.textStyle.size = s.fontSize;
    oin.waitFirst = CaptureWaitFirst;
    oin.first = first;
    oin.others = count > 1 ? CaptureOthers() : nullptr;
    OverlayResult res = {};
    g_overlayOpen = true;
    OverlayAction action = OverlayRun(&oin, &res);
    g_overlayOpen = false;
    CaptureCleanup();
    OverlayReleaseGraphics();
    if (action == OVERLAY_FAILED) NotifyUser(L"No screenshot", L"The screen could not be captured.");

    const RECT sel = res.selection;
    const int bestMon = FramesBestMonitor(frames, count, sel);
    Image img = {};
    bool havePicture = false;
    if (action == OVERLAY_CONFIRM || action == OVERLAY_COPY || action == OVERLAY_SAVE || action == OVERLAY_SAVE_AS)
        havePicture = MakePicture(frames, count, res, &img);
    if (LogGetLevel() >= LOG_DEBUG) {
        for (int i = 0; i < count; i++)
            LogDebug(L"monitor %d: %d,%d %dx%d, %u dpi%s%s", i + 1, frames[i].rc.left, frames[i].rc.top, frames[i].img.w,
                     frames[i].img.h, frames[i].dpi, frames[i].primary ? L", primary" : L"", frames[i].hdrWhite > 0 ? L", HDR" : L"");
    }
    FramesFree(frames, count);
    if (havePicture) {
        NameTokens tokens = { now, ModeName(res.mode), bestMon };
        FinishStart(&img, &s, Saves(action), nullptr, tokens, Finished);
    }
    OverlayDestroy();
    CaptureUnlock(lock);

    LogDebug(L"timing: spawn %u ms, overlay visible %u ms after hotkey (%u ms after main), fg step %d",
             Ms(t0, tMain.QuadPart, freq.QuadPart), Ms(t0, res.shown.QuadPart, freq.QuadPart),
             Ms(tMain.QuadPart, res.shown.QuadPart, freq.QuadPart), res.foregroundStep);
    LogDebug(L"paint: %d paints, %u us avg, %u us max, %d shapes", res.paints,
             res.paints ? (unsigned)(res.paintTicks * 1000000 / freq.QuadPart / res.paints) : 0,
             (unsigned)(res.paintMaxTicks * 1000000 / freq.QuadPart), res.shapeCount);
    if (action != OVERLAY_FAILED) {
        AppState next = current;
        if (s.rememberLastMode && res.mode != startMode) next.lastMode = res.mode;
        next.customColor = res.customColor;
        next.text = res.textStyle;
        SaveState(state, next);
    }
    FinishWait();
    SetThreadPriority(GetCurrentThread(), prevPrio);
    if (LogGetLevel() >= LOG_DEBUG) {
        PROCESS_MEMORY_COUNTERS pmc = { sizeof(pmc) };
        if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
            LogDebug(L"exit: action %d, selection %d,%d %dx%d, peak commit %lu KB, peak working set %lu KB", (int)action, sel.left, sel.top,
                     sel.right - sel.left, sel.bottom - sel.top, (unsigned long)(pmc.PeakPagefileUsage / 1024),
                     (unsigned long)(pmc.PeakWorkingSetSize / 1024));
    }
    return action == OVERLAY_FAILED ? 1 : 0;
}

// Minimal command-line tokenizer so --background never loads shell32.dll (CommandLineToArgvW).
static int ParseArgs(const wchar_t* cmd, wchar_t* storage, int storageCap, const wchar_t** argv, int maxArgs)
{
    int argc = 0, pos = 0;
    const wchar_t* p = cmd;
    while (*p && argc < maxArgs) {
        while (*p == L' ' || *p == L'\t') p++;
        if (!*p) break;
        argv[argc++] = storage + pos;
        bool inQuote = false;
        while (*p) {
            if (*p == L'"') {
                inQuote = !inQuote;
                p++;
            } else if (!inQuote && (*p == L' ' || *p == L'\t')) {
                break;
            } else {
                if (pos + 1 < storageCap) storage[pos++] = *p;
                p++;
            }
        }
        if (pos < storageCap) storage[pos++] = 0;
    }
    return argc;
}

static void HardenProcess()
{
    // Suppress Windows' modal "Bad Image (0xc0000428)" error dialog when the kernel blocks
    // third-party injectors (like OBS graphics-hook64.dll) under MicrosoftSignedOnly.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    // Block third-party DLL injectors (e.g. OBS graphics-hook64.dll, Discord/RTSS/overlay WH_CBT hooks)
    // from mapping into LiteShot and spawning background polling threads that burn idle CPU & RAM.
    // All Windows system DLLs and WHQL GPU drivers (D3D11/DXGI for HDR) remain allowed.
    PROCESS_MITIGATION_BINARY_SIGNATURE_POLICY sig = {};
    sig.MicrosoftSignedOnly = 1;
    SetProcessMitigationPolicy(ProcessSignaturePolicy, &sig, sizeof(sig));

    PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY ext = {};
    ext.DisableExtensionPoints = 1;
    SetProcessMitigationPolicy(ProcessExtensionPointDisablePolicy, &ext, sizeof(ext));
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    HardenProcess();
    static wchar_t argBuf[2048];
    const wchar_t* argv[32];
    int argc = ParseArgs(GetCommandLineW(), argBuf, ARRAYSIZE(argBuf), argv, ARRAYSIZE(argv));
    const wchar_t* settingsOverride = nullptr;
    long long t0 = 0;
    bool background = false, capture = false, quit = false, reload = false, openIni = false, help = false;
    int startup = 0;   // 1 = on, -1 = off

    for (int i = 1; i < argc; i++) {
        if (!lstrcmpiW(argv[i], L"--background") || !lstrcmpiW(argv[i], L"--silent")) background = true;
        else if (!lstrcmpiW(argv[i], L"--capture")) capture = true;
        else if (!lstrcmpiW(argv[i], L"--quit") || !lstrcmpiW(argv[i], L"--exit")) quit = true;
        else if (!lstrcmpiW(argv[i], L"--reload")) reload = true;
        else if (!lstrcmpiW(argv[i], L"--open-ini")) openIni = true;
        else if (!lstrcmpiW(argv[i], L"--ui") || !lstrcmpiW(argv[i], L"--settings")) {
            if (!lstrcmpiW(argv[i], L"--settings") && i + 1 < argc && argv[i + 1][0] != L'-')
                settingsOverride = argv[++i];
        } else if (!lstrcmpiW(argv[i], L"--help") || !lstrcmpiW(argv[i], L"-h") || !lstrcmpiW(argv[i], L"/?")) help = true;
        else if (!lstrcmpiW(argv[i], L"--t0") && i + 1 < argc) t0 = _wtoi64(argv[++i]);
        else if (!lstrcmpiW(argv[i], L"--startup") && i + 1 < argc) {
            const wchar_t* v = argv[++i];
            if (!lstrcmpiW(v, L"on") || !lstrcmpiW(v, L"1") || !lstrcmpiW(v, L"true")) startup = 1;
            else if (!lstrcmpiW(v, L"off") || !lstrcmpiW(v, L"0") || !lstrcmpiW(v, L"false")) startup = -1;
        }
    }

    if (quit) return DaemonSendQuit();
    if (reload) return DaemonSendReload();
    if (startup != 0) return DaemonSetStartup(startup > 0);

    const bool paths = PathsInit(settingsOverride);
    if (help) {
        wchar_t msg[1024];
        wsprintfW(msg,
                  L"LiteShot - single-process, trayless, minimal-hook screenshot tool\n\n"
                  L"Usage:\n"
                  L"  LiteShot.exe                  Start listener & open Settings UI\n"
                  L"  LiteShot.exe --background     Start silently with no window or tray icon\n"
                  L"  LiteShot.exe --capture        Take a screenshot immediately\n"
                  L"  LiteShot.exe --open-ini       Open settings.ini in text editor\n"
                  L"  LiteShot.exe --reload         Reload settings.ini\n"
                  L"  LiteShot.exe --startup on     Start silently with Windows\n"
                  L"  LiteShot.exe --startup off    Remove from Windows startup\n"
                  L"  LiteShot.exe --quit           Stop LiteShot\n\n"
                  L"Settings file:\n  %s",
                  paths ? PathSettingsFile() : L"%APPDATA%\\LiteShot\\settings.ini");
        MessageBoxW(nullptr, msg, L"LiteShot", MB_OK | MB_ICONINFORMATION);
        return 0;
    }

    if (!paths) {
        NotifyUser(L"LiteShot", L"The AppData folder was not found.");
        return 1;
    }

    if (openIni) {
        EnsureSettingsFile();
        ShellExecuteW(nullptr, L"open", PathSettingsFile(), nullptr, nullptr, SW_SHOWNORMAL);
        return 0;
    }

    if (capture) {
        if (DaemonIsRunning()) return DaemonSendCapture();
        SetCurrentProcessExplicitAppUserModelID(L"LiteShot.App");
        return RunCapture(t0);
    }
    return DaemonRun(settingsOverride, !background);
}
