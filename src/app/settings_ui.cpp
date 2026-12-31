#include "app/settings_ui.h"
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <strsafe.h>
#include <stdlib.h>
#include "resource_ids.h"
#include "app/daemon.h"
#include "common/appearance.h"
#include "common/hotkey_spec.h"
#include "common/ini.h"
#include "common/paths.h"
#include "common/settings.h"

static const wchar_t kUiClass[] = L"LiteShot.SettingsUI";
static const wchar_t kScrollClass[] = L"LiteShot.SettingsScroll";

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif

// Control IDs
enum {
    ID_BTN_CAPTURE = 1001,
    ID_BTN_TOGGLE_DAEMON,
    ID_BTN_OPEN_INI,
    ID_BTN_RESET,
    ID_BTN_SAVE,
    ID_BTN_CLOSE,

    // General & Shortcut
    ID_BTN_HOTKEY = 1100,
    ID_CHK_TAKEOVER,
    ID_CHK_ENABLED,
    ID_CHK_STARTUP,

    // Look & Appearance
    ID_CMB_STYLE = 1110,
    ID_CMB_BAR_STYLE,
    ID_CMB_TOOLBAR_POS,
    ID_CMB_THEME,
    ID_CHK_NO_ANIM,

    // After capture
    ID_CMB_ON_CONFIRM = 1120,
    ID_CHK_PLAY_SOUND,
    ID_CHK_CLOSE_COPY,
    ID_CHK_CLOSE_SAVE,
    ID_CHK_OPEN_FOLDER,

    // Saving
    ID_CHK_AUTO_SAVE = 1130,
    ID_EDT_FOLDER,
    ID_BTN_BROWSE,
    ID_CMB_FORMAT,
    ID_EDT_JPEG_QUALITY,
    ID_EDT_FILENAME,
    ID_CHK_SUBFOLDER_DATE,

    // Capture
    ID_CMB_DEFAULT_MODE = 1140,
    ID_CHK_REMEMBER_MODE,
    ID_CMB_FS_TARGET,
    ID_CHK_SHOW_DIMS,
    ID_CHK_INCLUDE_CURSOR,

    // Hiding & Markup
    ID_CMB_BLUR_MODE = 1150,
    ID_EDT_BLUR_STRENGTH,
    ID_CMB_DEFAULT_TOOL,
    ID_CHK_RECT_FILLED,
    ID_EDT_PALETTE,
    ID_EDT_FONT,
    ID_EDT_FONT_SIZE,
};

struct UiState {
    HWND hwnd;
    HWND scroll;
    const wchar_t* settingsOverride;

    UINT dpi;
    LiteLook look;
    bool dark;
    HBRUSH brBg, brSurface, brEdit;
    COLORREF colBg, colSurface, colEdit, colText, colSubtext, colAccent, colError, colOk;
    HFONT fTitle, fSection, fBody, fSmall;

    // Header / Footer controls
    HWND lblTitle, lblSubtitle, btnCapture, btnToggleDaemon, btnOpenIni;
    HWND btnReset, lblStatus, btnSave, btnClose;
    bool statusIsError;

    // Scrollable controls
    HWND btnHotkey, lblHotkeyHint, chkTakeover;
    HWND chkEnabled, chkStartup;
    HWND cmbStyle, cmbBarStyle, cmbToolbarPos, cmbTheme, chkNoAnim;
    HWND cmbOnConfirm, chkPlaySound, chkCloseCopy, chkCloseSave, chkOpenFolder;
    HWND chkAutoSave, edtFolder, btnBrowse, cmbFormat, edtJpegQuality, edtFilename, chkSubfolderDate;
    HWND cmbDefaultMode, chkRememberMode, cmbFsTarget, chkShowDims, chkIncludeCursor;
    HWND cmbBlurMode, edtBlurStrength, cmbDefaultTool, chkRectFilled, edtPalette, edtFont, edtFontSize;

    // Hotkey state
    bool recording;
    HotkeySpec hotkey;
    wchar_t hotkeyText[64];
    HotkeySpec savedHotkey;

    // Scroll state
    int contentHeight;
    int scrollY;
    int headerH;
    int footerH;
};

static UiState g_ui;

static int S(int px) { return MulDiv(px, (int)g_ui.dpi, 96); }

static COLORREF ToColorRef(unsigned rgb)
{
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

static HFONT MakeFont(int pt, int weight)
{
    LOGFONTW lf = {};
    lf.lfHeight = -MulDiv(pt, (int)g_ui.dpi, 72);
    lf.lfWeight = weight;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lstrcpyW(lf.lfFaceName, L"Segoe UI");
    return CreateFontIndirectW(&lf);
}

static void ApplyThemeToCtrl(HWND h, bool combo = false)
{
    if (!h) return;
    if (g_ui.dark) {
        SetWindowTheme(h, combo ? L"DarkMode_CFD" : L"DarkMode_Explorer", nullptr);
    } else {
        SetWindowTheme(h, L"Explorer", nullptr);
    }
}

static void SetStatus(const wchar_t* text, bool isError = false)
{
    g_ui.statusIsError = isError;
    SetWindowTextW(g_ui.lblStatus, text);
    InvalidateRect(g_ui.lblStatus, nullptr, TRUE);
}

static void UpdateDaemonStatus()
{
    wchar_t active[64] = L"";
    bool armed = DaemonGetActiveHotkey(active, ARRAYSIZE(active));
    wchar_t sub[192];
    if (armed) {
        StringCchPrintfW(sub, ARRAYSIZE(sub), L"Active (%s)  |  %s  |  Closing window keeps LiteShot running",
                         active, DaemonGetHotkeyMethod());
    } else {
        StringCchPrintfW(sub, ARRAYSIZE(sub), L"Hotkey inactive  |  Pick a shortcut or enable fallback & Save");
    }
    SetWindowTextW(g_ui.lblSubtitle, sub);
    InvalidateRect(g_ui.lblSubtitle, nullptr, TRUE);
}

static void UpdateHotkeyButton()
{
    if (g_ui.recording) {
        SetWindowTextW(g_ui.btnHotkey, L"Press a shortcut... (Esc to cancel)");
    } else {
        SetWindowTextW(g_ui.btnHotkey, g_ui.hotkeyText);
    }
}

static void SetComboItems(HWND cmb, const wchar_t* const* items, int count)
{
    SendMessageW(cmb, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < count; i++) SendMessageW(cmb, CB_ADDSTRING, 0, (LPARAM)items[i]);
}

static void LoadIntoUi()
{
    EnsureSettingsFile();
    Settings s;
    SettingsDefaults(&s);
    IniDoc doc;
    IniInit(&doc);
    bool oled = false, animations = true;
    if (IniLoadFile(&doc, PathSettingsFile()) == INI_OK) {
        SettingsReport rep;
        SettingsLoad(&s, &doc, &rep);
        wchar_t theme[32];
        oled = IniGet(&doc, L"appearance", L"theme", theme, ARRAYSIZE(theme)) && !lstrcmpiW(theme, L"oled");
        IniGetBool(&doc, L"appearance", L"animations", &animations);
    }
    IniFree(&doc);

    g_ui.hotkey = s.hotkey;
    g_ui.savedHotkey = s.hotkey;
    lstrcpynW(g_ui.hotkeyText, s.hotkeyText, ARRAYSIZE(g_ui.hotkeyText));
    g_ui.recording = false;
    UpdateHotkeyButton();
    SetWindowTextW(g_ui.lblHotkeyHint, L"Click to record a new keybind. Free combos use zero hooks.");
    Button_SetCheck(g_ui.chkTakeover, s.takeoverWindowsHandler ? BST_CHECKED : BST_UNCHECKED);

    Button_SetCheck(g_ui.chkEnabled, s.enabled ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(g_ui.chkStartup, DaemonIsStartupEnabled() ? BST_CHECKED : BST_UNCHECKED);

    ComboBox_SetCurSel(g_ui.cmbStyle, s.style == STYLE_WIN11 ? 1 : 0);
    ComboBox_SetCurSel(g_ui.cmbBarStyle, s.barStyle == BAR_SOLID ? 1 : 0);
    ComboBox_SetCurSel(g_ui.cmbToolbarPos, s.toolbarPosition);
    ComboBox_SetCurSel(g_ui.cmbTheme, oled ? 1 : 0);
    Button_SetCheck(g_ui.chkNoAnim, !animations ? BST_CHECKED : BST_UNCHECKED);

    ComboBox_SetCurSel(g_ui.cmbOnConfirm, (s.onConfirm & ACTION_SAVE) ? 1 : 0);
    Button_SetCheck(g_ui.chkPlaySound, s.playSound ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(g_ui.chkCloseCopy, s.closeAfterCopy ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(g_ui.chkCloseSave, s.closeAfterSave ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(g_ui.chkOpenFolder, s.openFolderAfterSave ? BST_CHECKED : BST_UNCHECKED);

    Button_SetCheck(g_ui.chkAutoSave, s.autoSave ? BST_CHECKED : BST_UNCHECKED);
    SetWindowTextW(g_ui.edtFolder, s.folder);
    ComboBox_SetCurSel(g_ui.cmbFormat, s.format);
    wchar_t num[32];
    wsprintfW(num, L"%d", s.jpegQuality);
    SetWindowTextW(g_ui.edtJpegQuality, num);
    SetWindowTextW(g_ui.edtFilename, s.filenamePattern);
    Button_SetCheck(g_ui.chkSubfolderDate, s.subfolderByDate ? BST_CHECKED : BST_UNCHECKED);

    ComboBox_SetCurSel(g_ui.cmbDefaultMode, s.defaultMode);
    Button_SetCheck(g_ui.chkRememberMode, s.rememberLastMode ? BST_CHECKED : BST_UNCHECKED);
    ComboBox_SetCurSel(g_ui.cmbFsTarget, s.fullscreenDefaultTarget);
    Button_SetCheck(g_ui.chkShowDims, s.showDimensions ? BST_CHECKED : BST_UNCHECKED);
    Button_SetCheck(g_ui.chkIncludeCursor, s.includeCursor ? BST_CHECKED : BST_UNCHECKED);

    ComboBox_SetCurSel(g_ui.cmbBlurMode, s.blurMode);
    wsprintfW(num, L"%d", s.blurStrength);
    SetWindowTextW(g_ui.edtBlurStrength, num);
    ComboBox_SetCurSel(g_ui.cmbDefaultTool, s.defaultTool);
    Button_SetCheck(g_ui.chkRectFilled, s.rectangleFilled ? BST_CHECKED : BST_UNCHECKED);

    wchar_t pal[128] = L"";
    for (int i = 0; i < s.paletteCount; i++) {
        wchar_t hex[12];
        wsprintfW(hex, L"%s#%06X", i ? L"," : L"", s.palette[i] & 0xFFFFFF);
        lstrcatW(pal, hex);
    }
    SetWindowTextW(g_ui.edtPalette, pal);
    SetWindowTextW(g_ui.edtFont, s.font);
    wsprintfW(num, L"%d", s.fontSize);
    SetWindowTextW(g_ui.edtFontSize, num);

    EnableWindow(g_ui.edtJpegQuality, s.format == FORMAT_JPG);
    UpdateDaemonStatus();
}

static bool TestHotkeyAvailable(const HotkeySpec& spec)
{
    // If it matches the hotkey our own daemon already holds, it's valid.
    if (DaemonIsRunning() && spec.mods == g_ui.savedHotkey.mods && spec.vk == g_ui.savedHotkey.vk) return true;
    const int kTestId = 0x5A5A;
    if (RegisterHotKey(g_ui.hwnd, kTestId, spec.mods | MOD_NOREPEAT, spec.vk)) {
        UnregisterHotKey(g_ui.hwnd, kTestId);
        return true;
    }
    return false;
}

static bool HandleRecordedKey(WPARAM vk)
{
    if (vk == VK_ESCAPE) {
        g_ui.recording = false;
        UpdateHotkeyButton();
        SetWindowTextW(g_ui.lblHotkeyHint, L"Recording cancelled.");
        return true;
    }
    // Ignore bare modifier keys while waiting for the main key.
    if (vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
        vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
        vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
        vk == VK_LWIN || vk == VK_RWIN)
        return true;

    UINT mods = 0;
    if (GetKeyState(VK_LWIN) & 0x8000 || GetKeyState(VK_RWIN) & 0x8000) mods |= MOD_WIN;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;

    HotkeySpec spec = { mods, (UINT)vk };
    wchar_t text[64];
    HotkeySpec parsed = {};
    if (!FormatHotkey(&spec, text, ARRAYSIZE(text)) || !ParseHotkey(text, &parsed)) {
        SetWindowTextW(g_ui.lblHotkeyHint, L"Invalid shortcut (letters/numbers need Ctrl, Alt, or Win).");
        return true;
    }

    g_ui.recording = false;
    bool free = TestHotkeyAvailable(parsed);
    bool takeover = Button_GetCheck(g_ui.chkTakeover) == BST_CHECKED;
    if (!free && !takeover) {
        UpdateHotkeyButton();
        wchar_t msg[180];
        StringCchPrintfW(msg, ARRAYSIZE(msg), L"%s is taken by Windows — enable 'Override Windows shortcuts' or pick another key.", text);
        SetWindowTextW(g_ui.lblHotkeyHint, msg);
        SetStatus(msg, true);
        return true;
    }

    g_ui.hotkey = parsed;
    lstrcpynW(g_ui.hotkeyText, text, ARRAYSIZE(g_ui.hotkeyText));
    UpdateHotkeyButton();
    if (free) {
        SetWindowTextW(g_ui.lblHotkeyHint, L"Available (kernel RegisterHotKey, zero hooks). Click Save & Apply.");
    } else {
        SetWindowTextW(g_ui.lblHotkeyHint, L"Owned by Windows — will use minimal fallback hook. Click Save & Apply.");
    }
    SetStatus(L"Shortcut updated — click Save & Apply.", false);
    return true;
}

static void BrowseFolder()
{
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dlg->SetTitle(L"Choose screenshot folder");
        wchar_t cur[MAX_PATH], expanded[MAX_PATH];
        GetWindowTextW(g_ui.edtFolder, cur, MAX_PATH);
        if (PathExpandFolder(cur, expanded, MAX_PATH)) {
            IShellItem* start = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(expanded, nullptr, IID_PPV_ARGS(&start)))) {
                dlg->SetFolder(start);
                start->Release();
            }
        }
        if (SUCCEEDED(dlg->Show(g_ui.hwnd))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                    SetWindowTextW(g_ui.edtFolder, path);
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

static bool SaveFromUi()
{
    wchar_t buf[256];
    auto readInt = [&](HWND edt, int lo, int hi, const wchar_t* name, int* out) -> bool {
        GetWindowTextW(edt, buf, ARRAYSIZE(buf));
        wchar_t* end = nullptr;
        long v = wcstol(buf, &end, 10);
        if (!buf[0] || *end || v < lo || v > hi) {
            wchar_t err[128];
            StringCchPrintfW(err, ARRAYSIZE(err), L"%s must be between %d and %d.", name, lo, hi);
            SetStatus(err, true);
            SetFocus(edt);
            return false;
        }
        *out = (int)v;
        return true;
    };

    int jpegQ = 92, blurStr = 12, fontSize = 24;
    if (!readInt(g_ui.edtJpegQuality, 1, 100, L"JPEG quality", &jpegQ)) return false;
    if (!readInt(g_ui.edtBlurStrength, 4, 48, L"Hide strength", &blurStr)) return false;
    if (!readInt(g_ui.edtFontSize, 6, 200, L"Text size", &fontSize)) return false;

    wchar_t folder[MAX_PATH], filename[128], palette[128], font[64];
    GetWindowTextW(g_ui.edtFolder, folder, ARRAYSIZE(folder));
    GetWindowTextW(g_ui.edtFilename, filename, ARRAYSIZE(filename));
    GetWindowTextW(g_ui.edtPalette, palette, ARRAYSIZE(palette));
    GetWindowTextW(g_ui.edtFont, font, ARRAYSIZE(font));
    if (!folder[0]) { SetStatus(L"Folder cannot be empty.", true); return false; }
    if (!filename[0]) { SetStatus(L"File name pattern cannot be empty.", true); return false; }

    EnsureSettingsFile();
    IniDoc doc;
    IniInit(&doc);
    IniLoadFile(&doc, PathSettingsFile());

    auto b = [](HWND chk) { return Button_GetCheck(chk) == BST_CHECKED ? L"true" : L"false"; };
    bool enabled = Button_GetCheck(g_ui.chkEnabled) == BST_CHECKED;

    IniSet(&doc, L"general", L"enabled", enabled ? L"true" : L"false");
    IniSet(&doc, L"hotkey", L"capture", g_ui.hotkeyText);
    IniSet(&doc, L"hotkey", L"takeover_windows_handler", b(g_ui.chkTakeover));

    static const wchar_t* const kStyle[] = { L"lite", L"win11" };
    static const wchar_t* const kBar[] = { L"blur", L"solid" };
    static const wchar_t* const kTbPos[] = { L"auto", L"below", L"above" };
    static const wchar_t* const kTheme[] = { L"windows", L"oled" };
    static const wchar_t* const kConfirm[] = { L"copy", L"copy,save" };
    static const wchar_t* const kFmt[] = { L"png", L"jpg", L"bmp" };
    static const wchar_t* const kMode[] = { L"region", L"window", L"fullscreen" };
    static const wchar_t* const kFs[] = { L"current_monitor", L"all" };
    static const wchar_t* const kBlur[] = { L"mosaic", L"blur" };
    static const wchar_t* const kTool[] = { L"pen", L"rectangle", L"arrow", L"text", L"blur", L"select" };

    int iStyle = ComboBox_GetCurSel(g_ui.cmbStyle);
    int iBar = ComboBox_GetCurSel(g_ui.cmbBarStyle);
    int iTbPos = ComboBox_GetCurSel(g_ui.cmbToolbarPos);
    int iTheme = ComboBox_GetCurSel(g_ui.cmbTheme);
    int iConfirm = ComboBox_GetCurSel(g_ui.cmbOnConfirm);
    int iFmt = ComboBox_GetCurSel(g_ui.cmbFormat);
    int iMode = ComboBox_GetCurSel(g_ui.cmbDefaultMode);
    int iFs = ComboBox_GetCurSel(g_ui.cmbFsTarget);
    int iBlur = ComboBox_GetCurSel(g_ui.cmbBlurMode);
    int iTool = ComboBox_GetCurSel(g_ui.cmbDefaultTool);

    IniSet(&doc, L"ui", L"style", kStyle[iStyle == 1 ? 1 : 0]);
    IniSet(&doc, L"ui", L"bar_style", kBar[iBar == 1 ? 1 : 0]);
    IniSet(&doc, L"ui", L"toolbar_position", kTbPos[iTbPos >= 0 && iTbPos < 3 ? iTbPos : 0]);
    IniSet(&doc, L"appearance", L"theme", kTheme[iTheme == 1 ? 1 : 0]);
    IniSet(&doc, L"appearance", L"animations", Button_GetCheck(g_ui.chkNoAnim) == BST_CHECKED ? L"false" : L"true");

    IniSet(&doc, L"after_capture", L"on_confirm", kConfirm[iConfirm == 1 ? 1 : 0]);
    IniSet(&doc, L"after_capture", L"play_sound", b(g_ui.chkPlaySound));
    IniSet(&doc, L"after_capture", L"close_after_copy", b(g_ui.chkCloseCopy));
    IniSet(&doc, L"after_capture", L"close_after_save", b(g_ui.chkCloseSave));
    IniSet(&doc, L"after_capture", L"open_folder_after_save", b(g_ui.chkOpenFolder));

    IniSet(&doc, L"saving", L"auto_save", b(g_ui.chkAutoSave));
    IniSet(&doc, L"saving", L"folder", folder);
    IniSet(&doc, L"saving", L"format", kFmt[iFmt >= 0 && iFmt < 3 ? iFmt : 0]);
    wsprintfW(buf, L"%d", jpegQ);
    IniSet(&doc, L"saving", L"jpeg_quality", buf);
    IniSet(&doc, L"saving", L"filename_pattern", filename);
    IniSet(&doc, L"saving", L"subfolder_by_date", b(g_ui.chkSubfolderDate));

    IniSet(&doc, L"capture", L"default_mode", kMode[iMode >= 0 && iMode < 3 ? iMode : 0]);
    IniSet(&doc, L"capture", L"remember_last_mode", b(g_ui.chkRememberMode));
    IniSet(&doc, L"capture", L"fullscreen_default_target", kFs[iFs == 1 ? 1 : 0]);
    IniSet(&doc, L"capture", L"show_dimensions", b(g_ui.chkShowDims));
    IniSet(&doc, L"capture", L"include_cursor", b(g_ui.chkIncludeCursor));

    IniSet(&doc, L"annotation", L"blur_mode", kBlur[iBlur == 1 ? 1 : 0]);
    wsprintfW(buf, L"%d", blurStr);
    IniSet(&doc, L"annotation", L"blur_strength", buf);
    IniSet(&doc, L"annotation", L"default_tool", kTool[iTool >= 0 && iTool < 6 ? iTool : 0]);
    IniSet(&doc, L"annotation", L"rectangle_filled", b(g_ui.chkRectFilled));
    if (palette[0]) IniSet(&doc, L"annotation", L"palette", palette);
    if (font[0]) IniSet(&doc, L"annotation", L"font", font);
    wsprintfW(buf, L"%d", fontSize);
    IniSet(&doc, L"annotation", L"font_size", buf);

    // Validate the resulting INI before saving so bad palette/filename values are caught.
    Settings test;
    SettingsDefaults(&test);
    SettingsReport rep = {};
    SettingsLoad(&test, &doc, &rep);
    if (rep.invalidCount > 0) {
        wchar_t err[160];
        StringCchPrintfW(err, ARRAYSIZE(err), L"Invalid value for %s.", rep.firstInvalid);
        SetStatus(err, true);
        IniFree(&doc);
        return false;
    }

    bool saved = IniSaveFile(&doc, PathSettingsFile(), false);
    IniFree(&doc);
    if (!saved) {
        SetStatus(L"Could not write settings.ini.", true);
        return false;
    }

    DaemonSetStartup(Button_GetCheck(g_ui.chkStartup) == BST_CHECKED);
    g_ui.savedHotkey = g_ui.hotkey;
    DaemonNotifyReload();

    UpdateDaemonStatus();
    SetStatus(L"Saved and applied.", false);
    return true;
}

static void ResetDefaults()
{
    if (MessageBoxW(g_ui.hwnd, L"Reset all LiteShot settings to their defaults?", L"LiteShot",
                    MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    DeleteFileW(PathSettingsFile());
    EnsureSettingsFile();
    LoadIntoUi();
    DaemonNotifyReload();
    SetStatus(L"Defaults restored.", false);
}

static void UpdateScrollBar()
{
    RECT rc;
    GetClientRect(g_ui.scroll, &rc);
    int viewH = rc.bottom - rc.top;
    int maxScroll = g_ui.contentHeight > viewH ? g_ui.contentHeight - viewH : 0;
    if (g_ui.scrollY > maxScroll) g_ui.scrollY = maxScroll;
    if (g_ui.scrollY < 0) g_ui.scrollY = 0;

    SCROLLINFO si = { sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS, 0, g_ui.contentHeight, (UINT)viewH, g_ui.scrollY, 0 };
    SetScrollInfo(g_ui.scroll, SB_VERT, &si, TRUE);
}

static void ScrollTo(int newY)
{
    RECT rc;
    GetClientRect(g_ui.scroll, &rc);
    int viewH = rc.bottom - rc.top;
    int maxScroll = g_ui.contentHeight > viewH ? g_ui.contentHeight - viewH : 0;
    if (newY < 0) newY = 0;
    if (newY > maxScroll) newY = maxScroll;
    int dy = g_ui.scrollY - newY;
    if (dy == 0) return;
    g_ui.scrollY = newY;
    ScrollWindowEx(g_ui.scroll, 0, dy, nullptr, nullptr, nullptr, nullptr, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    UpdateScrollBar();
}

static void BuildScrollControls(HWND parent, int width)
{
    HINSTANCE inst = GetModuleHandleW(nullptr);
    int pad = S(20);
    int labelW = S(185);
    int ctrlX = pad + labelW + S(12);
    int ctrlW = width - ctrlX - pad - S(20);
    int y = S(12);
    int rowH = S(30);
    int gap = S(6);

    auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style, DWORD ex, int x, int cy, int w, int h, int id, HFONT f, bool combo = false) {
        HWND c = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, x, cy, w, h, parent, (HMENU)(INT_PTR)id, inst, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)f, FALSE);
        ApplyThemeToCtrl(c, combo);
        return c;
    };

    auto section = [&](const wchar_t* title) {
        y += S(8);
        make(L"STATIC", title, SS_LEFT | SS_NOPREFIX, 0, pad, y, width - pad * 2, S(22), 0, g_ui.fSection);
        y += S(26);
    };

    auto label = [&](const wchar_t* text) {
        make(L"STATIC", text, SS_LEFT | SS_NOPREFIX | SS_CENTERIMAGE, 0, pad, y, labelW, rowH, 0, g_ui.fBody);
    };

    auto addCombo = [&](const wchar_t* text, int id, const wchar_t* const* items, int count) {
        label(text);
        HWND c = make(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, 0, ctrlX, y + S(2), ctrlW, S(220), id, g_ui.fBody, true);
        SetComboItems(c, items, count);
        y += rowH + gap;
        return c;
    };

    auto addCheck = [&](const wchar_t* text, int id) {
        HWND c = make(L"BUTTON", text, BS_AUTOCHECKBOX | WS_TABSTOP, 0, ctrlX, y + S(3), ctrlW, S(24), id, g_ui.fBody);
        y += S(28);
        return c;
    };

    auto addEdit = [&](const wchar_t* text, int id, int customW = 0) {
        label(text);
        int w = customW ? customW : ctrlW;
        HWND c = make(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP | WS_BORDER, 0, ctrlX, y + S(2), w, S(26), id, g_ui.fBody);
        y += rowH + gap;
        return c;
    };

    // 1. General & Shortcut
    section(L"Shortcut & Background");
    label(L"Capture shortcut");
    g_ui.btnHotkey = make(L"BUTTON", L"Win+Shift+S", BS_PUSHBUTTON | WS_TABSTOP, 0, ctrlX, y + S(1), ctrlW, S(28), ID_BTN_HOTKEY, g_ui.fBody);
    y += rowH + S(2);
    g_ui.lblHotkeyHint = make(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, 0, ctrlX, y, ctrlW, S(20), 0, g_ui.fSmall);
    y += S(22);
    g_ui.chkTakeover = addCheck(L"Override Windows shortcuts (minimal fallback hook for Win+Shift+S)", ID_CHK_TAKEOVER);
    g_ui.chkEnabled = addCheck(L"Enable global screenshot hotkey", ID_CHK_ENABLED);
    g_ui.chkStartup = addCheck(L"Start silently with Windows (no tray icon)", ID_CHK_STARTUP);

    // 2. Look & Appearance
    section(L"Look & Appearance");
    static const wchar_t* const kStyles[] = { L"Lite", L"Windows 11" };
    static const wchar_t* const kBars[] = { L"Acrylic", L"Solid" };
    static const wchar_t* const kTbPos[] = { L"Automatic", L"Below the selection", L"Above the selection" };
    static const wchar_t* const kThemes[] = { L"Follow Windows", L"OLED Black" };
    g_ui.cmbStyle = addCombo(L"Overlay style", ID_CMB_STYLE, kStyles, 2);
    g_ui.cmbBarStyle = addCombo(L"Toolbar material", ID_CMB_BAR_STYLE, kBars, 2);
    g_ui.cmbToolbarPos = addCombo(L"Toolbar position", ID_CMB_TOOLBAR_POS, kTbPos, 3);
    g_ui.cmbTheme = addCombo(L"Theme", ID_CMB_THEME, kThemes, 2);
    g_ui.chkNoAnim = addCheck(L"Disable overlay animations (instant snap)", ID_CHK_NO_ANIM);

    // 3. After Capture
    section(L"After Capture");
    static const wchar_t* const kConfirm[] = { L"Copy to clipboard", L"Copy and save to folder" };
    g_ui.cmbOnConfirm = addCombo(L"When you finish", ID_CMB_ON_CONFIRM, kConfirm, 2);
    g_ui.chkPlaySound = addCheck(L"Play sound after capture", ID_CHK_PLAY_SOUND);
    g_ui.chkCloseCopy = addCheck(L"Close overlay after copying", ID_CHK_CLOSE_COPY);
    g_ui.chkCloseSave = addCheck(L"Close overlay after saving", ID_CHK_CLOSE_SAVE);
    g_ui.chkOpenFolder = addCheck(L"Open folder after saving", ID_CHK_OPEN_FOLDER);

    // 4. Saving
    section(L"Saving");
    g_ui.chkAutoSave = addCheck(L"Auto-save every screenshot", ID_CHK_AUTO_SAVE);
    label(L"Save folder");
    int browseW = S(84);
    g_ui.edtFolder = make(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP | WS_BORDER, 0, ctrlX, y + S(2), ctrlW - browseW - S(8), S(26), ID_EDT_FOLDER, g_ui.fBody);
    g_ui.btnBrowse = make(L"BUTTON", L"Browse...", BS_PUSHBUTTON | WS_TABSTOP, 0, ctrlX + ctrlW - browseW, y + S(1), browseW, S(28), ID_BTN_BROWSE, g_ui.fBody);
    y += rowH + gap;
    static const wchar_t* const kFmts[] = { L"PNG", L"JPEG", L"BMP" };
    g_ui.cmbFormat = addCombo(L"Image format", ID_CMB_FORMAT, kFmts, 3);
    g_ui.edtJpegQuality = addEdit(L"JPEG quality (1-100)", ID_EDT_JPEG_QUALITY, S(90));
    g_ui.edtFilename = addEdit(L"File name pattern", ID_EDT_FILENAME);
    g_ui.chkSubfolderDate = addCheck(L"Organize in monthly subfolders (yyyy-MM)", ID_CHK_SUBFOLDER_DATE);

    // 5. Capture
    section(L"Capture");
    static const wchar_t* const kModes[] = { L"Region", L"Window", L"Full screen" };
    static const wchar_t* const kFsTargets[] = { L"Current monitor", L"All monitors" };
    g_ui.cmbDefaultMode = addCombo(L"Start in mode", ID_CMB_DEFAULT_MODE, kModes, 3);
    g_ui.chkRememberMode = addCheck(L"Remember last capture mode", ID_CHK_REMEMBER_MODE);
    g_ui.cmbFsTarget = addCombo(L"Full screen captures", ID_CMB_FS_TARGET, kFsTargets, 2);
    g_ui.chkShowDims = addCheck(L"Show selection dimensions", ID_CHK_SHOW_DIMS);
    g_ui.chkIncludeCursor = addCheck(L"Include mouse cursor", ID_CHK_INCLUDE_CURSOR);

    // 6. Hiding & Markup
    section(L"Hiding & Markup");
    static const wchar_t* const kBlurModes[] = { L"Safe mosaic (irreversible)", L"Blur (visual only)" };
    static const wchar_t* const kTools[] = { L"Pen", L"Rectangle", L"Arrow", L"Text", L"Hide", L"Select" };
    g_ui.cmbBlurMode = addCombo(L"Hide tool mode", ID_CMB_BLUR_MODE, kBlurModes, 2);
    g_ui.edtBlurStrength = addEdit(L"Hide strength (4-48)", ID_EDT_BLUR_STRENGTH, S(90));
    g_ui.cmbDefaultTool = addCombo(L"Default markup tool", ID_CMB_DEFAULT_TOOL, kTools, 6);
    g_ui.chkRectFilled = addCheck(L"Filled rectangles by default", ID_CHK_RECT_FILLED);
    g_ui.edtPalette = addEdit(L"Palette (#RRGGBB,...)", ID_EDT_PALETTE);
    g_ui.edtFont = addEdit(L"Text font", ID_EDT_FONT);
    g_ui.edtFontSize = addEdit(L"Text size (6-200)", ID_EDT_FONT_SIZE, S(90));

    g_ui.contentHeight = y + S(16);
}

static LRESULT HandleCtlColor(UINT msg, WPARAM wp, LPARAM lp)
{
    HDC dc = (HDC)wp;
    HWND ctrl = (HWND)lp;
    SetBkMode(dc, OPAQUE);
    if (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX) {
        SetTextColor(dc, g_ui.colText);
        SetBkColor(dc, g_ui.colEdit);
        return (LRESULT)g_ui.brEdit;
    }
    if (ctrl == g_ui.lblStatus) {
        SetTextColor(dc, g_ui.statusIsError ? g_ui.colError : g_ui.colOk);
        SetBkColor(dc, g_ui.colSurface);
        return (LRESULT)g_ui.brSurface;
    }
    if (ctrl == g_ui.lblTitle) {
        SetTextColor(dc, g_ui.colText);
        SetBkColor(dc, g_ui.colSurface);
        return (LRESULT)g_ui.brSurface;
    }
    if (ctrl == g_ui.lblSubtitle) {
        SetTextColor(dc, g_ui.colSubtext);
        SetBkColor(dc, g_ui.colSurface);
        return (LRESULT)g_ui.brSurface;
    }
    if (ctrl == g_ui.lblHotkeyHint) {
        SetTextColor(dc, g_ui.colSubtext);
        SetBkColor(dc, g_ui.colBg);
        return (LRESULT)g_ui.brBg;
    }
    SetTextColor(dc, g_ui.colText);
    SetBkColor(dc, g_ui.colBg);
    return (LRESULT)g_ui.brBg;
}

static LRESULT CALLBACK ScrollWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        return HandleCtlColor(msg, wp, lp);
    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect((HDC)wp, &rc, g_ui.brBg);
        return 1;
    }
    case WM_VSCROLL: {
        SCROLLINFO si = { sizeof(si), SIF_ALL };
        GetScrollInfo(hwnd, SB_VERT, &si);
        int y = g_ui.scrollY;
        switch (LOWORD(wp)) {
        case SB_LINEUP: y -= S(32); break;
        case SB_LINEDOWN: y += S(32); break;
        case SB_PAGEUP: y -= (int)si.nPage; break;
        case SB_PAGEDOWN: y += (int)si.nPage; break;
        case SB_THUMBTRACK: y = si.nTrackPos; break;
        }
        ScrollTo(y);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        int delta = GET_WHEEL_DELTA_WPARAM(wp);
        ScrollTo(g_ui.scrollY - (delta * S(48) / WHEEL_DELTA));
        return 0;
    }
    case WM_COMMAND:
        return SendMessageW(g_ui.hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void LayoutMain(int w, int h)
{
    int pad = S(16);
    MoveWindow(g_ui.lblTitle, pad, S(12), S(200), S(26), TRUE);
    MoveWindow(g_ui.lblSubtitle, pad, S(40), w - pad * 2, S(20), TRUE);

    int btnY = S(14), btnH = S(28);
    int wIni = S(76), wTog = S(104), wCap = S(118);
    int x = w - pad - wIni;
    MoveWindow(g_ui.btnOpenIni, x, btnY, wIni, btnH, TRUE);
    x -= wTog + S(8);
    MoveWindow(g_ui.btnToggleDaemon, x, btnY, wTog, btnH, TRUE);
    x -= wCap + S(8);
    MoveWindow(g_ui.btnCapture, x, btnY, wCap, btnH, TRUE);

    MoveWindow(g_ui.scroll, 0, g_ui.headerH, w, h - g_ui.headerH - g_ui.footerH, TRUE);
    UpdateScrollBar();

    int fy = h - g_ui.footerH + S(12);
    MoveWindow(g_ui.btnReset, pad, fy, S(110), S(30), TRUE);
    int wClose = S(78), wSave = S(106);
    MoveWindow(g_ui.btnClose, w - pad - wClose, fy, wClose, S(30), TRUE);
    MoveWindow(g_ui.btnSave, w - pad - wClose - S(8) - wSave, fy, wSave, S(30), TRUE);
    MoveWindow(g_ui.lblStatus, pad + S(122), fy + S(6), w - pad * 2 - S(122) - wClose - wSave - S(18), S(20), TRUE);
}

static LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        return HandleCtlColor(msg, wp, lp);
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        RECT hdr = { 0, 0, rc.right, g_ui.headerH };
        RECT ftr = { 0, rc.bottom - g_ui.footerH, rc.right, rc.bottom };
        FillRect(dc, &hdr, g_ui.brSurface);
        FillRect(dc, &ftr, g_ui.brSurface);
        HBRUSH div = CreateSolidBrush(g_ui.dark ? RGB(52, 52, 56) : RGB(218, 218, 222));
        RECT d1 = { 0, g_ui.headerH - 1, rc.right, g_ui.headerH };
        RECT d2 = { 0, rc.bottom - g_ui.footerH, rc.right, rc.bottom - g_ui.footerH + 1 };
        FillRect(dc, &d1, div);
        FillRect(dc, &d2, div);
        DeleteObject(div);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_SIZE:
        LayoutMain(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_MOUSEWHEEL:
        return SendMessageW(g_ui.scroll, msg, wp, lp);
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == ID_BTN_HOTKEY && code == BN_CLICKED) {
            g_ui.recording = !g_ui.recording;
            UpdateHotkeyButton();
            SetWindowTextW(g_ui.lblHotkeyHint, g_ui.recording
                                                   ? L"Press any key combination now (Esc to cancel)..."
                                                   : L"Click to record a new keybind (zero keyboard hooks).");
            return 0;
        }
        if (id == ID_BTN_CAPTURE && code == BN_CLICKED) {
            ShowWindow(hwnd, SW_MINIMIZE);
            Sleep(120);
            DaemonNotifyCapture();
            return 0;
        }
        if (id == ID_BTN_TOGGLE_DAEMON && code == BN_CLICKED) {
            DaemonNotifyQuit();
            return 0;
        }
        if (id == ID_BTN_OPEN_INI && code == BN_CLICKED) {
            EnsureSettingsFile();
            ShellExecuteW(hwnd, L"open", PathSettingsFile(), nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        if (id == ID_BTN_BROWSE && code == BN_CLICKED) {
            BrowseFolder();
            return 0;
        }
        if (id == ID_CMB_FORMAT && code == CBN_SELCHANGE) {
            EnableWindow(g_ui.edtJpegQuality, ComboBox_GetCurSel(g_ui.cmbFormat) == FORMAT_JPG);
            return 0;
        }
        if (id == ID_BTN_RESET && code == BN_CLICKED) {
            ResetDefaults();
            return 0;
        }
        if (id == ID_BTN_SAVE && code == BN_CLICKED) {
            SaveFromUi();
            return 0;
        }
        if (id == ID_BTN_CLOSE && code == BN_CLICKED) {
            DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (g_ui.brBg) { DeleteObject(g_ui.brBg); g_ui.brBg = nullptr; }
        if (g_ui.brSurface) { DeleteObject(g_ui.brSurface); g_ui.brSurface = nullptr; }
        if (g_ui.brEdit) { DeleteObject(g_ui.brEdit); g_ui.brEdit = nullptr; }
        if (g_ui.fTitle) { DeleteObject(g_ui.fTitle); g_ui.fTitle = nullptr; }
        if (g_ui.fSection) { DeleteObject(g_ui.fSection); g_ui.fSection = nullptr; }
        if (g_ui.fBody) { DeleteObject(g_ui.fBody); g_ui.fBody = nullptr; }
        if (g_ui.fSmall) { DeleteObject(g_ui.fSmall); g_ui.fSmall = nullptr; }
        g_ui.hwnd = nullptr;
        g_ui.scroll = nullptr;
        g_ui.recording = false;
        // Trim unused UI pages back down once the Settings UI closes.
        SetProcessWorkingSetSizeEx(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1, 0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void SettingsUiOpen(const wchar_t* settingsOverride)
{
    if (g_ui.hwnd && IsWindow(g_ui.hwnd)) {
        if (IsIconic(g_ui.hwnd)) ShowWindow(g_ui.hwnd, SW_RESTORE);
        ShowWindow(g_ui.hwnd, SW_SHOW);
        SetForegroundWindow(g_ui.hwnd);
        UpdateDaemonStatus();
        return;
    }

    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    ZeroMemory(&g_ui, sizeof(g_ui));
    g_ui.settingsOverride = settingsOverride;

    LiteLookLoad(LITE_MODE_APP, &g_ui.look);
    g_ui.dark = !g_ui.look.light;
    if (g_ui.look.oled) {
        g_ui.colBg = RGB(10, 10, 12);
        g_ui.colSurface = RGB(0, 0, 0);
        g_ui.colEdit = RGB(20, 20, 24);
        g_ui.colText = RGB(245, 245, 247);
        g_ui.colSubtext = RGB(160, 160, 168);
    } else if (g_ui.dark) {
        g_ui.colBg = RGB(28, 28, 30);
        g_ui.colSurface = RGB(36, 36, 40);
        g_ui.colEdit = RGB(44, 44, 48);
        g_ui.colText = RGB(245, 245, 247);
        g_ui.colSubtext = RGB(170, 170, 178);
    } else {
        g_ui.colBg = RGB(243, 243, 246);
        g_ui.colSurface = RGB(255, 255, 255);
        g_ui.colEdit = RGB(255, 255, 255);
        g_ui.colText = RGB(24, 24, 28);
        g_ui.colSubtext = RGB(100, 100, 108);
    }
    g_ui.colAccent = ToColorRef(g_ui.look.accent);
    g_ui.colError = g_ui.dark ? RGB(255, 130, 140) : RGB(196, 43, 28);
    g_ui.colOk = g_ui.dark ? RGB(108, 203, 95) : RGB(15, 123, 15);

    g_ui.brBg = CreateSolidBrush(g_ui.colBg);
    g_ui.brSurface = CreateSolidBrush(g_ui.colSurface);
    g_ui.brEdit = CreateSolidBrush(g_ui.colEdit);

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_APP));
    wc.lpszClassName = kUiClass;
    RegisterClassW(&wc);

    WNDCLASSW sc = {};
    sc.lpfnWndProc = ScrollWndProc;
    sc.hInstance = inst;
    sc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    sc.lpszClassName = kScrollClass;
    RegisterClassW(&sc);

    g_ui.dpi = GetDpiForSystem();
    int winW = S(620), winH = S(680);
    int screenW = GetSystemMetrics(SM_CXSCREEN), screenH = GetSystemMetrics(SM_CYSCREEN);
    g_ui.hwnd = CreateWindowExW(0, kUiClass, L"LiteShot Settings",
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME | WS_CLIPCHILDREN,
                                (screenW - winW) / 2, (screenH - winH) / 2, winW, winH,
                                nullptr, nullptr, inst, nullptr);
    if (!g_ui.hwnd) return;

    g_ui.dpi = GetDpiForWindow(g_ui.hwnd);
    BOOL darkVal = g_ui.dark ? TRUE : FALSE;
    DwmSetWindowAttribute(g_ui.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkVal, sizeof(darkVal));

    g_ui.fTitle = MakeFont(14, FW_SEMIBOLD);
    g_ui.fSection = MakeFont(10, FW_SEMIBOLD);
    g_ui.fBody = MakeFont(9, FW_NORMAL);
    g_ui.fSmall = MakeFont(8, FW_NORMAL);
    g_ui.headerH = S(70);
    g_ui.footerH = S(54);

    auto makeMain = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id, HFONT f) {
        HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g_ui.hwnd, (HMENU)(INT_PTR)id, inst, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)f, FALSE);
        ApplyThemeToCtrl(c);
        return c;
    };

    g_ui.lblTitle = makeMain(L"STATIC", L"LiteShot", SS_LEFT | SS_NOPREFIX, 0, g_ui.fTitle);
    g_ui.lblSubtitle = makeMain(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, 0, g_ui.fSmall);
    g_ui.btnCapture = makeMain(L"BUTTON", L"Take Screenshot", BS_PUSHBUTTON | WS_TABSTOP, ID_BTN_CAPTURE, g_ui.fBody);
    g_ui.btnToggleDaemon = makeMain(L"BUTTON", L"Quit LiteShot", BS_PUSHBUTTON | WS_TABSTOP, ID_BTN_TOGGLE_DAEMON, g_ui.fBody);
    g_ui.btnOpenIni = makeMain(L"BUTTON", L"Open INI", BS_PUSHBUTTON | WS_TABSTOP, ID_BTN_OPEN_INI, g_ui.fBody);

    g_ui.btnReset = makeMain(L"BUTTON", L"Reset Defaults", BS_PUSHBUTTON | WS_TABSTOP, ID_BTN_RESET, g_ui.fBody);
    g_ui.lblStatus = makeMain(L"STATIC", L"", SS_LEFT | SS_NOPREFIX, 0, g_ui.fSmall);
    g_ui.btnSave = makeMain(L"BUTTON", L"Save & Apply", BS_DEFPUSHBUTTON | WS_TABSTOP, ID_BTN_SAVE, g_ui.fBody);
    g_ui.btnClose = makeMain(L"BUTTON", L"Close", BS_PUSHBUTTON | WS_TABSTOP, ID_BTN_CLOSE, g_ui.fBody);

    RECT client;
    GetClientRect(g_ui.hwnd, &client);
    g_ui.scroll = CreateWindowExW(0, kScrollClass, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_CLIPCHILDREN,
                                  0, g_ui.headerH, client.right, client.bottom - g_ui.headerH - g_ui.footerH,
                                  g_ui.hwnd, nullptr, inst, nullptr);
    ApplyThemeToCtrl(g_ui.scroll);
    BuildScrollControls(g_ui.scroll, client.right);
    LoadIntoUi();
    LayoutMain(client.right, client.bottom);

    ShowWindow(g_ui.hwnd, SW_SHOW);
    UpdateWindow(g_ui.hwnd);
    SetForegroundWindow(g_ui.hwnd);
}

void SettingsUiClose()
{
    if (g_ui.hwnd && IsWindow(g_ui.hwnd)) DestroyWindow(g_ui.hwnd);
}

bool SettingsUiPreTranslate(MSG* msg)
{
    if (!g_ui.hwnd || !IsWindow(g_ui.hwnd)) return false;
    if (g_ui.recording && (msg->message == WM_KEYDOWN || msg->message == WM_SYSKEYDOWN))
        return HandleRecordedKey(msg->wParam);
    if (msg->message == WM_KEYDOWN && msg->wParam == VK_ESCAPE && !g_ui.recording) {
        if (msg->hwnd == g_ui.hwnd || IsChild(g_ui.hwnd, msg->hwnd)) {
            DestroyWindow(g_ui.hwnd);
            return true;
        }
    }
    return IsDialogMessageW(g_ui.hwnd, msg) != FALSE;
}

void SettingsUiRefreshStatus()
{
    if (g_ui.hwnd && IsWindow(g_ui.hwnd)) UpdateDaemonStatus();
}
