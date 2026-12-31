// Unit tests for src/common, src/core and src/tools.
// Plain asserts, no framework. Exit code = number of failures.
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <algorithm>
#include <initializer_list>
#include "common/hotkey_spec.h"
#include "ini.h"
#include "common/settings.h"
#include "appearance.h"
#include "core/capture.h"
#include "core/export.h"
#include "core/filename.h"
#include "core/finish.h"
#include "core/hdr.h"
#include "tools/canvas.h"
#include "tools/doc.h"
#include "tools/effect.h"
#include "tools/render.h"
#include "tools/textedit.h"
#include <wincodec.h>
#include <sddl.h>

static int g_failures, g_checks;

#define CHECK(cond) do { g_checks++; if (!(cond)) { g_failures++; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static bool Get(const IniDoc* d, const wchar_t* s, const wchar_t* k, const wchar_t* want)
{
    wchar_t v[256];
    return IniGet(d, s, k, v, 256) && wcscmp(v, want) == 0;
}

static void TestIniRead()
{
    IniDoc d;
    IniInit(&d);
    IniLoadText(&d,
        L"; top comment\r\n"
        L"[General]\r\n"
        L"  Enabled = true   ; inline comment\r\n"
        L"name=Segoe UI\r\n"
        L"palette=#FF0000,#00FF00\r\n"
        L"semi=a;b\r\n"
        L"empty=\r\n"
        L"emptyc=   ; only a comment\r\n"
        L"# hash comment\r\n"
        L"enabled=false\r\n"
        L"[other]\r\n"
        L"enabled=other\r\n");
    CHECK(Get(&d, L"general", L"enabled", L"true"));   // case-insensitive, first wins
    CHECK(Get(&d, L"GENERAL", L"NAME", L"Segoe UI"));
    CHECK(Get(&d, L"general", L"palette", L"#FF0000,#00FF00"));
    CHECK(Get(&d, L"general", L"semi", L"a;b"));        // ; without space is part of the value
    CHECK(Get(&d, L"general", L"empty", L""));
    CHECK(Get(&d, L"general", L"emptyc", L""));
    CHECK(Get(&d, L"other", L"enabled", L"other"));
    wchar_t v[8];
    CHECK(!IniGet(&d, L"general", L"missing", v, 8));
    CHECK(!IniGet(&d, L"nosection", L"enabled", v, 8));
    IniFree(&d);
}

static void TestIniUtf8()
{
    IniDoc d;
    IniInit(&d);
    const char bom[] = "\xEF\xBB\xBF[a]\nk=v\xC3\xA9\n";
    CHECK(IniLoadUtf8(&d, bom, (int)strlen(bom)));
    CHECK(d.bom);
    CHECK(Get(&d, L"a", L"k", L"vé"));
    const char bad[] = "[a]\nk=\xFF\xFE\n";
    CHECK(!IniLoadUtf8(&d, bad, (int)strlen(bad)));
    CHECK(IniLoadUtf8(&d, "", 0));
    CHECK(d.len == 0);
    IniFree(&d);
}

static void TestIniWrite()
{
    IniDoc d;
    IniInit(&d);
    const wchar_t* original =
        L"; keep me\r\n"
        L"[general]\r\n"
        L"enabled=true      ; flag\r\n"
        L"unknown_key=42\r\n"
        L"\r\n"
        L"; comment for next section\r\n"
        L"[toolkit_extra]\r\n"
        L"x=1\r\n";
    IniLoadText(&d, original);

    CHECK(IniSet(&d, L"general", L"enabled", L"false"));
    CHECK(wcscmp(d.text,
        L"; keep me\r\n"
        L"[general]\r\n"
        L"enabled=false      ; flag\r\n"
        L"unknown_key=42\r\n"
        L"\r\n"
        L"; comment for next section\r\n"
        L"[toolkit_extra]\r\n"
        L"x=1\r\n") == 0);

    CHECK(IniSet(&d, L"general", L"start_with_windows", L"false"));   // new key goes after the last key
    CHECK(wcsstr(d.text, L"unknown_key=42\r\nstart_with_windows=false\r\n\r\n; comment for next section") != nullptr);

    CHECK(IniSet(&d, L"hotkey", L"capture", L"Win+Shift+S"));        // new section at the end
    CHECK(wcsstr(d.text, L"x=1\r\n\r\n[hotkey]\r\ncapture=Win+Shift+S\r\n") != nullptr);
    CHECK(Get(&d, L"hotkey", L"capture", L"Win+Shift+S"));
    CHECK(Get(&d, L"toolkit_extra", L"x", L"1"));

    CHECK(!IniSet(&d, L"general", L"enabled", L"a\r\nb"));          // line break rejected
    CHECK(!IniSet(&d, L"general", L"enabled", L"a ;b"));            // would read back as a comment
    IniFree(&d);

    // Empty value right before a comment keeps the comment a comment.
    IniLoadText(&d, L"[a]\nk=   ; note\n");
    CHECK(IniSet(&d, L"a", L"k", L"x"));
    CHECK(Get(&d, L"a", L"k", L"x"));
    CHECK(wcscmp(d.text, L"[a]\nk=   x ; note\n") == 0);   // LF file stays LF
    IniFree(&d);

    // No trailing newline.
    IniLoadText(&d, L"[a]\nk=1");
    CHECK(IniSet(&d, L"a", L"j", L"2"));
    CHECK(wcscmp(d.text, L"[a]\nk=1\nj=2\n") == 0);
    IniFree(&d);

    // Empty document.
    CHECK(IniSet(&d, L"general", L"enabled", L"false"));
    CHECK(wcscmp(d.text, L"[general]\r\nenabled=false\r\n") == 0);
    IniFree(&d);
}

static void TestIniFileRoundTrip()
{
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    wsprintfW(path, L"%sliteshot_unit_%lu.ini", dir, GetCurrentProcessId());
    IniDoc d;
    IniInit(&d);
    CHECK(IniLoadFile(&d, path) == INI_MISSING);
    const char content[] = "\xEF\xBB\xBF; c\r\n[general]\r\nenabled=true\r\n";
    IniLoadUtf8(&d, content, (int)strlen(content));
    CHECK(IniSet(&d, L"general", L"enabled", L"false"));
    CHECK(IniSaveFile(&d, path));
    IniFree(&d);
    CHECK(IniLoadFile(&d, path) == INI_OK);
    CHECK(d.bom);
    CHECK(wcscmp(d.text, L"; c\r\n[general]\r\nenabled=false\r\n") == 0);
    IniFree(&d);
    DeleteFileW(path);
}

// Any text file of the project; IniDoc happens to read UTF-8.
static void LoadText(IniDoc* d, const wchar_t* name)
{
    wchar_t path[MAX_PATH];
    wsprintfW(path, L"%s/%s", LITESHOT_SOURCE_DIR, name);
    IniInit(d);
    CHECK(IniLoadFile(d, path) == INI_OK);
}

// Copies the text between open and close, after from, into out. Returns where it ends, null when there is none.
static const wchar_t* Between(const wchar_t* from, const wchar_t* open, const wchar_t* close, wchar_t* out, int cch)
{
    const wchar_t* a = wcsstr(from, open);
    const wchar_t* b = a ? wcsstr(a + wcslen(open), close) : nullptr;
    if (!b) return nullptr;
    a += wcslen(open);
    lstrcpynW(out, a, (int)(b - a) + 1 < cch ? (int)(b - a) + 1 : cch);
    return b;
}

// What settings.cpp makes of the default file with one key changed.
static int InvalidWith(const wchar_t* section, const wchar_t* key, const wchar_t* value, Settings* out)
{
    IniDoc d;
    LoadText(&d, L"res/settings.default.ini");
    CHECK(IniSet(&d, section, key, value));
    SettingsReport rep;
    SettingsDefaults(out);
    SettingsLoad(out, &d, &rep);
    IniFree(&d);
    return rep.invalidCount;
}

// settings.cpp and settings.default.ini know the same keys with the same defaults.
static void TestSettingsAgree()
{
    IniDoc ini;
    LoadText(&ini, L"res/settings.default.ini");
    Settings a, b;
    SettingsDefaults(&a);
    SettingsDefaults(&b);
    SettingsReport rep;
    SettingsLoad(&b, &ini, &rep);
    CHECK(rep.invalidCount == 0);
    if (rep.invalidCount) wprintf(L"  first invalid: %s\n", rep.firstInvalid);
    CHECK(memcmp(&a, &b, sizeof(Settings)) == 0);

    // Every key of the default file (outside [appearance], which appearance.h reads) is read by settings.cpp.
    wchar_t section[64] = L"", line[512], want[256];
    int keys = 0;
    for (const wchar_t* p = ini.text; *p;) {
        const wchar_t* end = wcschr(p, L'\n');
        if (!end) end = p + wcslen(p);
        lstrcpynW(line, p, (int)(end - p) + 1);
        p = *end ? end + 1 : end;
        wchar_t* eq = wcschr(line, L'=');
        if (line[0] == L'[') Between(line, L"[", L"]", section, 64);
        if (line[0] == L';' || line[0] == L'[' || !eq) continue;
        if (!lstrcmpiW(section, L"appearance")) continue;
        *eq = 0;
        keys++;
        CHECK(IniGet(&ini, section, line, want, 256));
        const bool read = InvalidWith(section, line, L"zz", &b) || memcmp(&a, &b, sizeof(Settings));
        CHECK(read);
        if (!read) wprintf(L"  [%s] %s: not read by settings.cpp\n", section, line);
    }
    CHECK(keys > 30);
    CHECK(InvalidWith(L"annotation", L"blur_mode", L"pixelate", &b) == 0 && b.blurMode == BLUR_MOSAIC);
    IniFree(&ini);
}

// The shared look: every color that carries text is readable on its ground.
static void TestLook()
{
    const BYTE palette[32] = { 0x9C, 0xEB, 0xFF, 0, 0x40, 0xBD, 0xFF, 0 };
    CHECK(LiteAccentShade(palette, 0x0078D4, 1, 0x1C1C1C, false) == 0x40BDFF);
    CHECK(LiteContrast(LiteAccentShade(palette, 0x0078D4, 4, 0xEEEEEE, true), 0xEEEEEE) >= 4.5f);
    CHECK(LiteContrast(LiteAccentShade(nullptr, 0x202020, 1, 0x1C1C1C, false), 0x1C1C1C) >= 4.5f);
    CHECK(LiteContrast(LiteReadable(0xFFFF00, 0xEEEEEE, true), 0xEEEEEE) >= 4.5f);
    for (LiteMode mode : { LITE_MODE_SYSTEM, LITE_MODE_APP }) {
        LiteLook look;
        LiteLookLoad(mode, &look);
        CHECK(look.highContrast || LiteContrast(look.onAccent, look.accent) >= 4.0f);
        CHECK(look.highContrast || LiteContrast(look.accentText, look.c.panel.solid) >= 4.5f);
    }
}
static void TestSettingsEmpty()
{
    IniDoc d;
    IniInit(&d);
    Settings a, b;
    SettingsDefaults(&a);
    SettingsDefaults(&b);
    SettingsReport rep;
    SettingsLoad(&b, &d, &rep);
    CHECK(rep.invalidCount == 0);
    CHECK(memcmp(&a, &b, sizeof(Settings)) == 0);
}

static void TestSettingsInvalid()
{
    IniDoc d;
    IniInit(&d);
    IniLoadText(&d,
        L"[general]\nenabled=maybe\nlog_level=debug\n"
        L"[capture]\ndim_opacity=7\ndefault_mode=WINDOW\n"
        L"[annotation]\npalette=#000000,#ffffff\ndefault_color_index=4\nwidths=1,2\nfont_size=24x\n"
        L"[after_capture]\non_confirm=none\n"
        L"[saving]\nfilename_pattern=a/b\nformat=jpg\n"
        L"[clipboard]\nformats=dib\n"
        L"[hotkey]\ncapture=Shift+S\n");
    Settings s;
    SettingsDefaults(&s);
    SettingsReport rep;
    SettingsLoad(&s, &d, &rep);
    CHECK(s.enabled == true);                 // invalid -> default
    CHECK(s.logLevel == LOG_DEBUG);
    CHECK(s.dimOpacity == 0.45f);
    CHECK(s.defaultMode == MODE_WINDOW);      // enum names are case-insensitive
    CHECK(s.paletteCount == 2 && s.palette[1] == 0xFFFFFF);
    CHECK(s.defaultColorIndex == 0);          // 4 is out of range for 2 colors
    CHECK(s.widths[0] == 2 && s.widths[2] == 8);
    CHECK(s.fontSize == 24);
    CHECK(s.onConfirm == 0);
    CHECK(wcscmp(s.filenamePattern, L"LiteShot_{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}") == 0);
    CHECK(s.format == FORMAT_JPG);
    CHECK(s.clipboardFormats == CLIP_DIB);
    CHECK(s.hotkey.mods == (MOD_WIN | MOD_SHIFT) && s.hotkey.vk == 'S');
    // enabled, dim_opacity, default_color_index, widths, font_size, filename_pattern, capture
    CHECK(rep.invalidCount == 7);
    CHECK(wcscmp(rep.firstInvalid, L"[general] enabled") == 0);
    IniFree(&d);
}

static void TestHotkeys()
{
    HotkeySpec h;
    wchar_t t[64];
    CHECK(ParseHotkey(L"Win+Shift+S", &h) && h.mods == (MOD_WIN | MOD_SHIFT) && h.vk == 'S');
    CHECK(ParseHotkey(L" ctrl + alt + f12 ", &h) && h.mods == (MOD_CONTROL | MOD_ALT) && h.vk == VK_F12);
    CHECK(FormatHotkey(&h, t, 64) && wcscmp(t, L"Ctrl+Alt+F12") == 0);
    CHECK(ParseHotkey(L"PrintScreen", &h) && h.mods == 0 && h.vk == VK_SNAPSHOT);
    CHECK(ParseHotkey(L"shift+windows+s", &h) && FormatHotkey(&h, t, 64) && wcscmp(t, L"Win+Shift+S") == 0);
    CHECK(ParseHotkey(L"Alt+PrtSc", &h) && h.vk == VK_SNAPSHOT);
    CHECK(ParseHotkey(L"Ctrl+Shift+4", &h) && h.vk == '4');
    CHECK(!ParseHotkey(L"S", &h));           // bare letter breaks typing
    CHECK(!ParseHotkey(L"Shift+S", &h));     // so does Shift+letter
    CHECK(!ParseHotkey(L"Win+", &h));
    CHECK(!ParseHotkey(L"Win+Shift", &h));
    CHECK(!ParseHotkey(L"Win+Win+S", &h));
    CHECK(!ParseHotkey(L"Win+S+D", &h));
    CHECK(!ParseHotkey(L"Win+F25", &h));
    CHECK(!ParseHotkey(L"Foo+S", &h));
    CHECK(!ParseHotkey(L"", &h));
}

static void TestFilePattern()
{
    NameTokens t = {};
    t.time.wYear = 2026; t.time.wMonth = 3; t.time.wDay = 7;
    t.time.wHour = 9; t.time.wMinute = 5; t.time.wSecond = 4; t.time.wMilliseconds = 42;
    t.mode = L"region";
    t.monitor = 2;
    wchar_t out[128];
    CHECK(ExpandPattern(L"LiteShot_{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}", &t, 1, out, 128));
    CHECK(wcscmp(out, L"LiteShot_2026-03-07_09-05-04") == 0);
    CHECK(ExpandPattern(L"{ms}_{n}_{mode}_{monitor}", &t, 12, out, 128));
    CHECK(wcscmp(out, L"042_12_region_2") == 0);
    CHECK(ExpandPattern(L"a{unknown}b{c", &t, 1, out, 128));   // unknown and unclosed stay as typed
    CHECK(wcscmp(out, L"a{unknown}b{c") == 0);
    CHECK(ExpandPattern(L"", &t, 1, out, 128) && out[0] == 0);
    CHECK(!ExpandPattern(L"{yyyy}{yyyy}", &t, 1, out, 8));        // does not fit
    CHECK(ExpandPattern(L"{yyyy}", &t, 1, out, 5) && wcscmp(out, L"2026") == 0);
    CHECK(PatternHasCounter(L"shot_{n}") && !PatternHasCounter(L"shot_{N}") && !PatternHasCounter(L"{nn}"));
    wchar_t sub[8];
    DateSubfolder(&t.time, sub);
    CHECK(wcscmp(sub, L"2026-03") == 0);
}

// Two monitors side by side with different heights, like 1920x1080 next to a portrait
// 1080x1920: the crop across the gap below the shorter one must be black.
static void TestCrop()
{
    MonitorFrame f[2] = {};
    SetRect(&f[0].rc, 0, 0, 4, 2);
    SetRect(&f[1].rc, 4, -1, 6, 4);
    CHECK(ImageAlloc(&f[0].img, 4, 2) && ImageAlloc(&f[1].img, 2, 5));
    for (int y = 0; y < 2; y++) for (int x = 0; x < 4; x++) f[0].img.px[y * 4 + x] = 0x100 * (DWORD)x + (DWORD)y;
    for (int y = 0; y < 5; y++) for (int x = 0; x < 2; x++) f[1].img.px[y * 2 + x] = 0x10000 * (DWORD)(x + 1) + (DWORD)y;
    RECT r = { 2, 0, 6, 3 };   // 4x3: rows 0-1 cross both monitors, row 2 only the right one
    Image out;
    CHECK(FramesCrop(f, 2, r, &out));
    CHECK(out.w == 4 && out.h == 3);
    CHECK(out.px[0] == (0xFF000000u | 0x200));            // (2,0) from monitor 1
    CHECK(out.px[1 * 4 + 1] == (0xFF000000u | 0x301));    // (3,1)
    CHECK(out.px[0 * 4 + 2] == (0xFF000000u | 0x10001));  // (4,0) is row 1 of monitor 2
    CHECK(out.px[2 * 4 + 3] == (0xFF000000u | 0x20003));  // (5,2)
    CHECK(out.px[2 * 4 + 0] == 0xFF000000u);              // (2,2): no monitor, black
    CHECK(FramesBestMonitor(f, 2, r) == 2);               // 8 pixels on monitor 2, 4 on monitor 1
    RECT left = { 0, 0, 3, 2 };
    CHECK(FramesBestMonitor(f, 2, left) == 1);
    ImageFree(&out);
    FramesFree(f, 2);
}

static bool DecodeSize(const EncodedImage* e, UINT* w, UINT* h, DWORD* firstPixel)
{
    IWICImagingFactory* f = nullptr;
    IWICStream* st = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    IWICFormatConverter* conv = nullptr;
    void* p = GlobalLock(e->mem);
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    if (SUCCEEDED(hr)) hr = f->CreateStream(&st);
    if (SUCCEEDED(hr)) hr = st->InitializeFromMemory((BYTE*)p, (DWORD)e->size);
    if (SUCCEEDED(hr)) hr = f->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnDemand, &dec);
    if (SUCCEEDED(hr)) hr = dec->GetFrame(0, &fr);
    if (SUCCEEDED(hr)) hr = fr->GetSize(w, h);
    if (SUCCEEDED(hr)) hr = f->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) hr = conv->Initialize(fr, GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom);
    WICRect one = { 0, 0, 1, 1 };
    if (SUCCEEDED(hr)) hr = conv->CopyPixels(&one, 4, 4, (BYTE*)firstPixel);
    if (conv) conv->Release();
    if (fr) fr->Release();
    if (dec) dec->Release();
    if (st) st->Release();
    if (f) f->Release();
    GlobalUnlock(e->mem);
    return SUCCEEDED(hr);
}

static void TestEncodeAndSave()
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Image img;
    CHECK(ImageAlloc(&img, 33, 17));
    for (int i = 0; i < 33 * 17; i++) img.px[i] = 0xFF123456;
    const int formats[3] = { FORMAT_PNG, FORMAT_JPG, FORMAT_BMP };
    for (int k = 0; k < 3; k++) {
        EncodedImage e;
        CHECK(SUCCEEDED(EncodeImage(&img, formats[k], 92, &e)) && e.size > 0);
        UINT w = 0, h = 0;
        DWORD px = 0;
        CHECK(DecodeSize(&e, &w, &h, &px));
        CHECK(w == 33 && h == 17);
        if (formats[k] != FORMAT_JPG) CHECK((px & 0xFFFFFF) == 0x123456);   // lossless formats keep the pixel
        EncodedFree(&e);
    }

    // The picture of a notification: always the same size, a small capture at most doubled, clear around it.
    EncodedImage thumb;
    UINT tw = 0, th = 0;
    DWORD corner = 1;
    CHECK(SUCCEEDED(EncodeThumb(&img, 200, 100, &thumb)) && DecodeSize(&thumb, &tw, &th, &corner));
    CHECK(tw == 200 && th == 100 && (corner & 0xFFFFFF) == 0);
    EncodedFree(&thumb);

    wchar_t dir[MAX_PATH];
    GetTempPathW(MAX_PATH, dir);
    lstrcatW(dir, L"liteshot_unit");
    CreateDirectoryW(dir, nullptr);
    NameTokens t = {};
    t.time.wYear = 2026; t.time.wMonth = 1; t.time.wDay = 2;
    t.mode = L"region";
    t.monitor = 1;
    const char data[] = "abc";
    wchar_t p1[MAX_PATH], p2[MAX_PATH], p3[MAX_PATH], c1[MAX_PATH], c2[MAX_PATH];
    CHECK(SaveUnique(dir, L"shot_{yyyy}", &t, L"png", data, 3, p1, MAX_PATH) == ERROR_SUCCESS);
    CHECK(SaveUnique(dir, L"shot_{yyyy}", &t, L"png", data, 3, p2, MAX_PATH) == ERROR_SUCCESS);
    CHECK(SaveUnique(dir, L"shot_{yyyy}", &t, L"png", data, 3, p3, MAX_PATH) == ERROR_SUCCESS);
    CHECK(wcsstr(p1, L"\\shot_2026.png") != nullptr);
    CHECK(wcsstr(p2, L"\\shot_2026_2.png") != nullptr);
    CHECK(wcsstr(p3, L"\\shot_2026_3.png") != nullptr);
    CHECK(SaveUnique(dir, L"c{n}", &t, L"jpg", data, 3, c1, MAX_PATH) == ERROR_SUCCESS);
    CHECK(SaveUnique(dir, L"c{n}", &t, L"jpg", data, 3, c2, MAX_PATH) == ERROR_SUCCESS);
    CHECK(wcsstr(c1, L"\\c1.jpg") != nullptr && wcsstr(c2, L"\\c2.jpg") != nullptr);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    CHECK(GetFileAttributesExW(p1, GetFileExInfoStandard, &fa) && fa.nFileSizeLow == 3);
    wchar_t bad[MAX_PATH];
    lstrcpyW(bad, dir);
    lstrcatW(bad, L"\\missing\\folder");
    CHECK(SaveUnique(bad, L"x", &t, L"png", data, 3, c1, MAX_PATH) == ERROR_PATH_NOT_FOUND);
    DeleteFileW(p1); DeleteFileW(p2); DeleteFileW(p3); DeleteFileW(c2);
    lstrcpyW(c1, dir); lstrcatW(c1, L"\\c1.jpg"); DeleteFileW(c1);
    RemoveDirectoryW(dir);
    ImageFree(&img);
    CoUninitialize();
}

// Canvas: a horizontal 4 px segment covers its rows fully, its neighbours not at all, and
// coverage of a rectangle stroke is exact on axis-aligned edges.
static void TestPrefix()
{
    IniDoc d;
    IniInit(&d);
    IniLoadText(&d, L"[saving]\nfilename_prefix=false\n");
    Settings s;
    SettingsDefaults(&s);
    SettingsReport rep;
    SettingsLoad(&s, &d, &rep);
    CHECK(rep.invalidCount == 0 && !s.filenamePrefix);
    CHECK(!lstrcmpW(s.filenamePattern, L"{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}"));
    IniFree(&d);
    // Only a leading LiteSnip goes; a pattern without it is unchanged.
    IniInit(&d);
    IniLoadText(&d, L"[saving]\nfilename_prefix=false\nfilename_pattern=shot_{n}\n");
    SettingsDefaults(&s);
    SettingsLoad(&s, &d, &rep);
    CHECK(!lstrcmpW(s.filenamePattern, L"shot_{n}"));
    IniFree(&d);
}

static void TestColors()
{
    CHECK(HsvToRgb(0, 1, 1) == 0xFF0000);
    CHECK(HsvToRgb(120, 1, 1) == 0x00FF00);
    CHECK(HsvToRgb(240, 1, 1) == 0x0000FF);
    CHECK(HsvToRgb(359.99f, 0, 1) == 0xFFFFFF);
    CHECK(HsvToRgb(200, 1, 0) == 0x000000);
    // Every palette default survives a round trip through HSV.
    static const DWORD kSamples[] = { 0xFF3B30, 0xFFCC00, 0x32ADE6, 0x123456, 0x808080, 0x000000, 0xFFFFFF };
    for (DWORD c : kSamples) {
        float h, sat, v;
        RgbToHsv(c, &h, &sat, &v);
        CHECK(HsvToRgb(h, sat, v) == c);
    }
    COLORREF c = 0;
    CHECK(ParseHexColor(L"#00ff7F", &c) && c == 0x00FF7F);
    CHECK(!ParseHexColor(L"00FF7F", &c) && !ParseHexColor(L"#00FF7", &c) && !ParseHexColor(L"#00FF7G", &c));
    Settings d;
    SettingsDefaults(&d);
    CHECK(d.paletteCount == 3 && d.palette[0] == 0xFF3B30 && d.palette[1] == 0x34C759 && d.palette[2] == 0xFFFFFF);
}

// A 8 x 4 screen at virtual (100, 50): pixel value 0x0000xy.
class TestSource : public PixelSource {
public:
    int reads = 0;
    void Read(const RECT& r, DWORD* out) const override
    {
        const_cast<TestSource*>(this)->reads++;
        int w = r.right - r.left;
        for (int y = r.top; y < r.bottom; y++)
            for (int x = r.left; x < r.right; x++) {
                bool in = x >= 100 && x < 108 && y >= 50 && y < 54;
                out[(y - r.top) * w + (x - r.left)] = in ? (DWORD)(((x - 100) << 4) | (y - 50)) : 0;
            }
    }
    RECT Bounds() const override { return RECT{ 100, 50, 108, 54 }; }
};

static void TestEffects()
{
    // Blur keeps a flat image flat and spreads a bright pixel.
    DWORD flat[25];
    for (DWORD& v : flat) v = 0x404040;
    CHECK(EffectApply(flat, 5, 5, BLUR_GAUSSIAN, 4));
    bool same = true;
    for (DWORD v : flat) same = same && v == 0x404040;
    CHECK(same);
    // Rounding stays exact for every strength: white stays white.
    for (int strength = 1; strength <= 400; strength++) {
        for (DWORD& v : flat) v = 0xFFFFFF;
        CHECK(EffectApply(flat, 5, 5, BLUR_GAUSSIAN, strength) && flat[0] == 0xFFFFFF && flat[12] == 0xFFFFFF);
    }
    DWORD dot[49] = {};
    dot[24] = 0xFFFFFF;
    CHECK(EffectApply(dot, 7, 7, BLUR_GAUSSIAN, 2));
    CHECK(dot[24] != 0xFFFFFF && dot[24] != 0 && dot[23] != 0 && (dot[24] & 0xFF) > (dot[0] & 0xFF));
    CHECK(dot[23] == dot[25] && dot[17] == dot[31] && dot[17] == dot[23]);   // the same in all four directions

    // The cache: same key, same buffer and no second read; another strength reads again.
    TestSource src;
    RECT r = { 100, 50, 108, 54 };
    const POINT o = { 0, 0 };
    const DWORD* a = EffectGet(&src, r, o, BLUR_MOSAIC, 4);
    const DWORD* b = EffectGet(&src, r, o, BLUR_MOSAIC, 4);
    CHECK(a && a == b && src.reads == 1);
    const DWORD* c = EffectGet(&src, r, o, BLUR_MOSAIC, 5);
    CHECK(c && src.reads == 2);
    // A new rectangle for the same owner reuses its buffer; another owner gets its own.
    const DWORD* d = EffectGet(&src, r, o, BLUR_MOSAIC, 6, &src);
    RECT smaller = { 100, 50, 107, 54 };
    CHECK(d && EffectGet(&src, smaller, o, BLUR_MOSAIC, 6, &src) == d);
    CHECK(EffectGet(&src, r, o, BLUR_MOSAIC, 6, &r) != d);
    EffectReset();
    CHECK(EffectGet(nullptr, r, o, BLUR_MOSAIC, 4) == nullptr);
}

// A page with one line of text on it.
struct Page : PixelSource {
    static const int W = 420, H = 200, X = 150, Y = 60;
    DWORD px[W * H];
    RECT ink;   // from the top of the digits to the baseline, as wide as the text
    Page(const wchar_t* face, int height, int weight, DWORD color, DWORD ground, const wchar_t* text)
    {
        HDC dc = CreateCompatibleDC(nullptr);
        BITMAPINFO bi = {};
        bi.bmiHeader = { sizeof(bi.bmiHeader), W, -H, 1, 32 };
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HFONT font = CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, face);
        SelectObject(dc, bmp);
        SelectObject(dc, font);
        for (int i = 0; i < W * H; i++) ((DWORD*)bits)[i] = ground;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(color >> 16 & 0xFF, color >> 8 & 0xFF, color & 0xFF));
        TextOutW(dc, X, Y, text, lstrlenW(text));
        GdiFlush();
        memcpy(px, bits, sizeof(px));
        TEXTMETRICW tm;
        SIZE size;
        GetTextMetricsW(dc, &tm);
        GetTextExtentPoint32W(dc, text, lstrlenW(text), &size);
        ink = { X, Y + tm.tmInternalLeading, X + size.cx, Y + tm.tmAscent };
        DeleteDC(dc);
        DeleteObject(bmp);
        DeleteObject(font);
    }
    void Read(const RECT& r, DWORD* out) const override
    {
        for (int y = r.top; y < r.bottom; y++)
            for (int x = r.left; x < r.right; x++) *out++ = px[y * W + x] & 0xFFFFFF;
    }
    RECT Bounds() const override { return RECT{ 0, 0, W, H }; }
};

struct Hidden {
    const wchar_t* face;
    int height, weight;
    DWORD color, ground;
    int pad;                 // how far the box reaches past the digits
    const wchar_t* format;   // the text, with the hidden digit as %c
};

// Hides each of the ten digits, then plays the attacker: hides all ten himself, in the same place and even with the
// same random key, and takes the digit whose picture is the closest. Returns how many of the ten he gets right; with
// ties he guesses, so 1 is chance.
static float Recovered(const Hidden& h, int mode, int strength)
{
    static DWORD out[10][Page::W * Page::H];
    int n = 0;
    for (int d = 0; d < 10; d++) {
        wchar_t text[32];
        swprintf_s(text, h.format, L'0' + d);
        const Page page(h.face, h.height, h.weight, h.color, h.ground, text);
        RECT box = page.ink;
        InflateRect(&box, h.pad, h.pad);
        n = (box.right - box.left) * (box.bottom - box.top);
        const DWORD* e = EffectGet(&page, box, POINT{ 0, 0 }, mode, strength);
        CHECK(e != nullptr);
        if (e) memcpy(out[d], e, n * sizeof(DWORD));
        EffectReset();
    }
    float right = 0;
    for (int d = 0; d < 10; d++) {
        unsigned long long best = ~0ULL, mine = 0;
        int ties = 0;
        for (int g = 0; g < 10; g++) {
            unsigned long long diff = 0;
            for (int i = 0; i < n; i++)
                for (int s = 0; s < 24; s += 8) diff += abs((int)(out[d][i] >> s & 255) - (int)(out[g][i] >> s & 255));
            if (g == d) mine = diff;
            if (diff < best) best = diff, ties = 0;
            ties += diff == best;
        }
        if (mine == best) right += 1.0f / ties;
    }
    return right;
}

// What the mosaic hides stays hidden.
static void TestMosaicHides()
{
    static const Hidden kCases[] = {
        { L"Segoe UI", 14, FW_NORMAL, 0x1A1A1A, 0xFFFFFF, 2, L"%c" },        // one digit, a loose box
        { L"Segoe UI", 14, FW_NORMAL, 0x1A1A1A, 0xFFFFFF, 0, L"%c" },        // a tight one
        { L"Segoe UI", 20, FW_BLACK, 0x000000, 0xFFFFFF, 0, L"%c" },         // more ink than ground in the box
        { L"Arial", 64, FW_BLACK, 0xFFFFFF, 0x202020, 0, L"%c" },
        { L"Consolas", 16, FW_NORMAL, 0xD4D4D4, 0x1E1E1E, 1, L"48%c27391" }, // one unknown digit of a number
        { L"Segoe UI", 28, FW_BOLD, 0xC02020, 0xF0F0F0, 4, L"DE%c4" },
    };
    for (const Hidden& h : kCases)
        for (int strength : { 4, 12, 48 }) {
            const float mosaic = Recovered(h, BLUR_MOSAIC, strength), blur = Recovered(h, BLUR_GAUSSIAN, strength);
            CHECK(fabsf(mosaic - 1.0f) < 0.01f);
            CHECK(blur > (strength > 12 ? 2.0f : 9.9f));   // the attack itself works
            if (mosaic > 1.01f) wprintf(L"  %s %d, strength %d: %.1f of 10 digits\n", h.face, h.height, strength, mosaic);
        }

    // Hiding the same place again gives the same blocks, also with a larger box: there is nothing to average.
    const Page page(L"Segoe UI", 20, FW_NORMAL, 0x1A1A1A, 0xFFFFFF, L"4711 0815");
    static DWORD first[Page::W * Page::H];
    const RECT box = { 140, 50, 260, 100 }, larger = { 120, 40, 300, 110 };
    const DWORD* e = EffectGet(&page, box, POINT{ 0, 0 }, BLUR_MOSAIC, 12);
    memcpy(first, e, 120 * 50 * sizeof(DWORD));
    EffectReset();
    e = EffectGet(&page, larger, POINT{ 0, 0 }, BLUR_MOSAIC, 12);
    bool same = true;
    int colors = 0;
    for (int y = 0; y < 50; y++)
        for (int x = 0; x < 120; x++) {
            same = same && e[(y + 10) * 180 + x + 20] == first[y * 120 + x];
            colors += x && first[y * 120 + x] != first[y * 120 + x - 1];
        }
    CHECK(same);
    CHECK(colors > 100);   // and it is a mosaic, not one flat color
    EffectReset();
}
static void TestCanvas()
{
    const int W = 40, H = 20;
    static DWORD px[W * H];
    static BYTE mask[W * H];
    for (int i = 0; i < W * H; i++) px[i] = 0x000000;
    Canvas c;
    RECT clip = { 100, 50, 100 + W, 50 + H };
    CHECK(CanvasInit(&c, px, W, 100, 50, clip, nullptr, mask, W * H));
    CanvasSegment(&c, 105.5f, 60.0f, 130.5f, 60.0f, 2.0f);   // rows 58..61 inside
    CanvasFill(&c, 0xFF0000);
    CHECK(px[(58 - 50) * W + 15] == 0xFF0000);
    CHECK(px[(61 - 50) * W + 15] == 0xFF0000);
    CHECK(px[(57 - 50) * W + 15] == 0);
    CHECK(px[(62 - 50) * W + 15] == 0);
    bool clean = true;
    for (int i = 0; i < W * H; i++) clean = clean && mask[i] == 0;
    CHECK(clean);   // CanvasFill clears what it used
    // Clipping: nothing outside the clip is touched.
    CanvasClip(&c, RECT{ 100, 50, 110, 70 });
    CanvasSegment(&c, 100.0f, 52.5f, 140.0f, 52.5f, 0.5f);
    CanvasFill(&c, 0x00FF00);
    CHECK(px[(52 - 50) * W + 5] == 0x00FF00);
    CHECK(px[(52 - 50) * W + 15] == 0);
    // Half-pixel rectangle edge: 50% coverage, blended.
    Canvas d;
    for (int i = 0; i < W * H; i++) px[i] = 0;
    CHECK(CanvasInit(&d, px, W, 100, 50, clip, nullptr, mask, W * H));
    CanvasRoundRect(&d, 109.5f, 55.0f, 120.0f, 65.0f, 0.0f);
    CanvasFill(&d, 0xFFFFFF);
    DWORD half = px[(60 - 50) * W + 9];
    CHECK((half & 0xFF) >= 126 && (half & 0xFF) <= 129);
    CHECK(!CanvasInit(&d, px, W, 100, 50, clip, nullptr, mask, W * H - 1));   // mask too small
}

static float Unit(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

// The coverage builders skip pixels that cannot be covered. The masks must equal those of
// plain loops over every pixel, and CanvasFill must clear all of them.
static void TestCanvasMasks()
{
    const int W = 97, H = 71, OX = -20, OY = 30;
    static DWORD px[W * H];
    static BYTE mask[W * H], want[W * H];
    Canvas c;
    RECT clip = { OX, OY, OX + W, OY + H };
    auto check = [&] {
        CHECK(memcmp(mask, want, sizeof(mask)) == 0);
        for (DWORD& v : px) v = 0;
        CanvasFill(&c, 0xFFFFFF);
        bool painted = true, clean = true;
        for (int i = 0; i < W * H; i++) {
            painted = painted && (px[i] & 0xFF) == want[i];
            clean = clean && !mask[i];
        }
        CHECK(painted);
        CHECK(clean);
    };
    CHECK(CanvasInit(&c, px, W, OX, OY, clip, nullptr, mask, W * H));

    static const float segs[][4] = {
        { -10.5f, 40.5f, 60.5f, 95.5f }, { 60.5f, 40.5f, -10.5f, 95.5f },   // diagonal, both ways
        { 20.5f, 35.5f, 24.5f, 98.5f },                                     // steep
        { -15.5f, 60.5f, 70.5f, 63.5f }, { -15.5f, 60.0f, 70.5f, 60.02f },  // nearly horizontal
        { -15.5f, 60.5f, 70.5f, 60.5f }, { 30.5f, 35.5f, 30.5f, 95.5f },    // horizontal, vertical
        { 30.5f, 60.5f, 30.5f, 60.5f },                                     // zero length
        { -400.0f, -300.0f, 500.0f, 420.0f }, { -90.0f, 0.0f, -60.0f, 200.0f },   // across the clip, outside it
    };
    for (const float* s : segs)
        for (float hw : { 0.5f, 1.0f, 4.5f, 20.0f }) {
            CanvasSegment(&c, s[0], s[1], s[2], s[3], hw);
            float dx = s[2] - s[0], dy = s[3] - s[1], len2 = dx * dx + dy * dy, inv = len2 > 0.0f ? 1.0f / len2 : 0.0f;
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    float qx = x + OX + 0.5f - s[0], qy = y + OY + 0.5f - s[1];
                    float t = Unit((qx * dx + qy * dy) * inv), ex = qx - t * dx, ey = qy - t * dy;
                    want[y * W + x] = (BYTE)(Unit(hw + 0.5f - sqrtf(ex * ex + ey * ey)) * 255.0f + 0.5f);
                }
            check();
        }

    static const float rects[][4] = {
        { -10.5f, 40.5f, 60.5f, 90.5f }, { -10.25f, 40.75f, 60.25f, 90.25f }, { 60.0f, 90.0f, -10.0f, 40.0f },
        { -100.0f, 0.0f, 200.0f, 200.0f }, { -100.0f, 40.5f, 20.5f, 60.5f }, { 10.5f, 50.5f, 13.5f, 53.5f },
    };
    for (const float* q : rects)
        for (float radius : { 0.0f, 4.0f, 30.0f }) {
            if (q[0] > q[2]) continue;
            CanvasRoundRect(&c, q[0], q[1], q[2], q[3], radius);
            const float hx = (q[2] - q[0]) / 2, hy = (q[3] - q[1]) / 2, rad = fminf(radius, fminf(hx, hy));
            for (int y = 0; y < H; y++)
                for (int x = 0; x < W; x++) {
                    const float qx = fabsf(x + OX + 0.5f - q[0] - hx) - hx + rad, qy = fabsf(y + OY + 0.5f - q[1] - hy) - hy + rad;
                    const float sd = hypotf(fmaxf(qx, 0), fmaxf(qy, 0)) + fminf(fmaxf(qx, qy), 0) - rad;
                    want[y * W + x] = (BYTE)(Unit(0.5f - sd) * 255.0f + 0.5f);
                }
            check();
        }
}

static void TestSnap()
{
    auto is = [](POINT p, int x, int y) { return p.x == x && p.y == y; };
    POINT o = { 100, 100 };
    CHECK(is(SnapPoint(o, POINT{ 150, 110 }, false), 150, 100));   // 11 degrees: horizontal
    CHECK(is(SnapPoint(o, POINT{ 90, 40 }, false), 100, 40));      // vertical
    CHECK(is(SnapPoint(o, POINT{ 150, 130 }, false), 140, 140));   // 31 degrees: diagonal
    CHECK(is(SnapPoint(o, POINT{ 60, 120 }, false), 70, 130));
    CHECK(is(SnapPoint(o, o, false), 100, 100));
    CHECK(is(SnapPoint(o, POINT{ 150, 110 }, true), 150, 150));    // the longer side wins
    CHECK(is(SnapPoint(o, POINT{ 90, 40 }, true), 40, 40));
    CHECK(is(SnapPoint(o, POINT{ 130, 60 }, true), 140, 60));
}

// Draws s on a plain ground, only inside clip, as the overlay does for a dirty rectangle.
const int kPadW = 400, kPadH = 240;
static DWORD g_pad[2][kPadW * kPadH];

static bool Paint(DWORD* px, const Shape* s, DWORD ground, RECT clip = { 0, 0, kPadW, kPadH })
{
    static BYTE mask[kPadW * kPadH];
    for (int y = clip.top; y < clip.bottom; y++)
        for (int x = clip.left; x < clip.right; x++) px[y * kPadW + x] = ground;
    Canvas c;
    CHECK(CanvasInit(&c, px, kPadW, 0, 0, clip, nullptr, mask, kPadW * kPadH));
    ToolById(s->tool)->Draw(s, &c);
    return !c.failed;
}

static Shape MakeText(const wchar_t* t, int x = 40, int y = 40, const wchar_t* face = L"Segoe UI")
{
    Shape s = {};
    s.tool = TOOL_TEXT;
    s.color = 0xFF3B30;
    s.fontPx = 24;
    lstrcpynW(s.face, face, LF_FACESIZE);
    ShapeAddPoint(&s, POINT{ x, y });
    ShapeAppendText(&s, t, lstrlenW(t));
    ShapeUpdate(&s);
    return s;
}

// The bounds of a shape hold every pixel it changes, its shadow too, and a picture drawn in parts is the picture drawn
// at once. The overlay repaints parts, the file is drawn in bands: both must show the same.
static void TestMarks()
{
    Shape shapes[6] = {};
    const int ids[] = { TOOL_ARROW, TOOL_ARROW, TOOL_RECTANGLE, TOOL_RECTANGLE, TOOL_PEN };
    for (int i = 0; i < 5; i++) {
        Shape& s = shapes[i];
        s.tool = ids[i];
        s.color = i == 1 ? 0x101010 : 0x0078D4;
        s.width = i == 1 ? 24 : 5;
        s.filled = i == 3;
        const ITool* t = ToolById(s.tool);
        t->Begin(&s, POINT{ 60, 180 });
        t->Drag(&s, POINT{ 130, 90 });
        t->Drag(&s, POINT{ 300, 70 });
        t->End(&s);
        ShapeUpdate(&s);
    }
    shapes[5] = MakeText(L"Wf \x01F0gj\n\u00C5\U0001F600");
    shapes[5].italic = shapes[5].underline = true;
    shapes[5].fontPx = 60;
    ShapeUpdate(&shapes[5]);
    for (Shape& s : shapes) {
        const DWORD ground = 0x808080;
        CHECK(Paint(g_pad[0], &s, ground));
        bool inside = true, drawn = false;
        for (int y = 0; y < kPadH; y++)
            for (int x = 0; x < kPadW; x++) {
                const bool hit = (g_pad[0][y * kPadW + x] & 0xFFFFFF) != ground;
                drawn = drawn || hit;
                if (const POINT p = { x, y }; hit && !PtInRect(&s.bounds, p)) inside = false;
            }
        CHECK(drawn && inside);
        for (int y = 0; y < kPadH; y += 37)
            for (int x = 0; x < kPadW; x += 53)
                Paint(g_pad[1], &s, ground, RECT{ x, y, x + 53 < kPadW ? x + 53 : kPadW, y + 37 < kPadH ? y + 37 : kPadH });
        CHECK(!memcmp(g_pad[0], g_pad[1], sizeof(g_pad[0])));
        ShapeFree(&s);
    }
    // A dark shadow shows light colors on a light ground, a light one dark colors on a dark ground.
    CHECK(ShadowColor(0xFFFFFF) == 0 && ShadowColor(0xFF3B30) == 0 && ShadowColor(0) == 0xFFFFFF);
}

// A notch stays empty, corners are rounded, and the winding does not matter.
static void TestPolygon()
{
    static BYTE mask[40 * 40], first[40 * 40];
    static DWORD px[40 * 40];
    Canvas c;
    CHECK(CanvasInit(&c, px, 40, 0, 0, RECT{ 0, 0, 40, 40 }, nullptr, mask, 40 * 40));
    const float v[8] = { 5, 5, 35, 5, 20, 20, 5, 35 }, back[8] = { 5, 35, 20, 20, 35, 5, 5, 5 };   // a square without its lower right half
    CanvasPolygon(&c, v, 4);
    CHECK(mask[10 * 40 + 10] == 255 && mask[30 * 40 + 30] == 0 && mask[5 * 40 + 5] > 200);
    CopyMemory(first, mask, sizeof(mask));
    CanvasFill(&c, 0);
    CanvasPolygon(&c, back, 4);
    CHECK(!memcmp(first, mask, sizeof(mask)));
    CanvasFill(&c, 0);
    CanvasPolygon(&c, v, 4, 4);
    CHECK(mask[10 * 40 + 10] == 255 && mask[5 * 40 + 5] == 0 && mask[5 * 40 + 14] > 200);   // the corner is gone, the edge is not
    CanvasFill(&c, 0);
    CanvasTaper(&c, 5, 20, 35, 20, 1, 6);
    CHECK(mask[16 * 40 + 8] == 0 && mask[16 * 40 + 32] == 255 && mask[20 * 40 + 8] > 0);
    CanvasFill(&c, 0);
}

// While a stroke is drawn, only PenTail is painted again. What it leaves out must not have changed.
static void TestPenTail()
{
    for (int width : { 1, 4, 16 }) {
        Shape s = {};
        s.tool = TOOL_PEN;
        s.color = 0xFF3B30;
        s.width = width;
        const ITool* t = ToolById(TOOL_PEN);
        srand(5);
        POINT p = { 200, 120 };
        t->Begin(&s, p);
        Paint(g_pad[0], &s, 0xFFFFFF);
        int wrong = 0;
        for (int i = 0; i < 120; i++) {
            const int far_ = i % 7 ? 8 : 90;
            p.x = std::clamp<LONG>(p.x + rand() % (2 * far_) - far_, 30, kPadW - 30);
            p.y = std::clamp<LONG>(p.y + rand() % (2 * far_) - far_, 30, kPadH - 30);
            t->Drag(&s, p);
            RECT tail = PenTail(&s), all = { 0, 0, kPadW, kPadH };
            IntersectRect(&tail, &tail, &all);
            Paint(g_pad[0], &s, 0xFFFFFF, tail);
            Paint(g_pad[1], &s, 0xFFFFFF);
            if (memcmp(g_pad[0], g_pad[1], sizeof(g_pad[0]))) wrong++;
            CHECK(s.pts[s.count - 1].x == p.x && s.pts[s.count - 1].y == p.y);   // always up to the pointer
        }
        CHECK(!wrong);
        const int n = s.count;
        CHECK(t->End(&s) && s.count == n);   // nothing jumps at the release
        ShapeFree(&s);
    }
}

static void TestText()
{
    // Places go around what a person sees as one character: a family emoji, a skin tone, an accent.
    Shape s = MakeText(L"a\U0001F468\u200D\U0001F469\u200D\U0001F467b\U0001F44D\U0001F3FDe\u0301");
    const int places[] = { 0, 1, 9, 10, 14, 16 };
    int left = -1;
    for (int i = 0; i < 6; i++) {
        CHECK(TextStep(&s, places[i], 1) == places[i < 5 ? i + 1 : 5]);
        CHECK(TextStep(&s, places[i], -1) == places[i ? i - 1 : 0]);
        const RECT r = TextCaretRect(&s, places[i]);
        CHECK(r.left > left && TextHit(&s, POINT{ r.left, (r.top + r.bottom) / 2 }) == places[i]);
        left = r.left;
    }
    CHECK(TextCaretRect(&s).left == left);
    ShapeFree(&s);

    // Calibri joins "tti" to one glyph, the caret still goes between them.
    s = MakeText(L"attic", 40, 40, L"Calibri");
    for (int i = 0; i < 5; i++) CHECK(TextStep(&s, i, 1) == i + 1 && TextCaretRect(&s, i).left < TextCaretRect(&s, i + 1).left);
    ShapeFree(&s);

    s = MakeText(L"ab\n\ncd\n");
    const RECT one = TextCaretRect(&s, 2), two = TextCaretRect(&s, 3), last = TextCaretRect(&s);
    CHECK(one.left > 40 && one.top == 40 && two.left == 40 && two.top >= one.bottom - 1 && last.left == 40 && last.top > two.bottom);
    CHECK(TextHit(&s, POINT{ 900, one.top + 5 }) == 2);    // behind the line: before its line break
    CHECK(TextHit(&s, POINT{ 900, two.top + 5 }) == 3);
    CHECK(TextHit(&s, POINT{ -900, -900 }) == 0);
    CHECK(TextHit(&s, POINT{ 900, 900 }) == s.len);
    CHECK(s.bounds.bottom >= last.bottom);
    ShapeFree(&s);

    // A font that is not there any more still gives text, and an empty text has a caret of one line.
    s = MakeText(L"x", 40, 40, L"No such font");
    CHECK(Paint(g_pad[0], &s, 0xFFFFFF) && TextCaretRect(&s).left > 40);
    s.len = 0;
    const RECT empty = TextCaretRect(&s);
    CHECK(empty.left == 40 && empty.bottom - empty.top >= 24);
    ShapeFree(&s);

    // Text that cannot be drawn stops the export.
    Image img;
    CHECK(ImageAlloc(&img, 100, 100));
    s = MakeText(L"secret", 10, 10);
    CHECK(RenderShapes(&s, 1, &img, POINT{ 0, 0 }));
    s.fontPx = 0;
    ShapeUpdate(&s);
    CHECK(!RenderShapes(&s, 1, &img, POINT{ 0, 0 }));
    ShapeFree(&s);
    ImageFree(&img);
}

static void TestTextEdit()
{
    Shape s = MakeText(L"");
    static TextEdit e;
    e.open(&s);
    auto is = [&](const wchar_t* want, int caret) { return !lstrcmpW(s.text ? s.text : L"", want) && e.caret == caret && !e.selected(); };
    auto put = [&](const wchar_t* t) { CHECK(e.insert(t, lstrlenW(t))); };
    auto type = [&](const wchar_t* t) { for (; *t; t++) CHECK(e.insert(t, 1)); };
    CHECK(!e.undo(false) && !e.undo(true));
    e.erase(-1, false);
    e.erase(1, true);
    e.move(TEXT_UP, false);
    CHECK(s.len == 0 && e.caret == 0);

    // Every word is one step back.
    type(L"one two");
    CHECK(is(L"one two", 7));
    CHECK(e.undo(false) && is(L"one", 3));
    CHECK(e.undo(false) && is(L"", 0) && !e.undo(false));
    CHECK(e.undo(true) && e.undo(true) && is(L"one two", 7) && !e.undo(true));
    CHECK(e.undo(false));
    type(L"!");
    CHECK(is(L"one!", 4) && !e.undo(true));   // a change ends the steps forward

    // Selection: typing replaces it, delete removes it, left and right leave at its ends.
    e.select(0, 3);
    put(L"1\n2");
    CHECK(is(L"1\n2!", 3));
    e.select(3, 1);
    CHECK(e.from() == 1 && e.to() == 3);
    e.move(TEXT_RIGHT, false);
    CHECK(e.caret == 3 && !e.selected());
    e.select(1, 3);
    e.move(TEXT_LEFT, false);
    CHECK(e.caret == 1);
    e.move(TEXT_RIGHT, true);
    e.move(TEXT_RIGHT, true);
    CHECK(e.from() == 1 && e.to() == 3);
    e.erase(-1, false);
    CHECK(is(L"1!", 1));
    CHECK(e.undo(false) && e.from() == 1 && e.to() == 3);   // and undo selects it again

    // Whole characters and whole words.
    e.select(0, s.len);
    put(L"go, \U0001F468\u200D\U0001F469 e\u0301te\u0301 now");
    e.move(TEXT_HOME, false);
    const int stops[] = { 2, 4, 10, 16, 19 };
    for (int at : stops) {
        e.move(TEXT_WORD_RIGHT, false);
        CHECK(e.caret == at);
    }
    for (int at : { 16, 10, 4, 2, 0 }) {
        e.move(TEXT_WORD_LEFT, false);
        CHECK(e.caret == at);
    }
    e.selectWord(12);
    CHECK(e.from() == 10 && e.to() == 15);
    e.select(9, 9);
    e.erase(-1, false);
    CHECK(is(L"go,  e\u0301te\u0301 now", 4));
    e.erase(1, true);
    CHECK(is(L"go, e\u0301te\u0301 now", 4));
    e.erase(1, false);
    CHECK(is(L"go, te\u0301 now", 4));
    e.erase(-1, true);
    CHECK(is(L"gote\u0301 now", 2));

    // Lines. Up and down come back to where they started, over short lines too.
    e.select(0, s.len);
    put(L"mmmmmm\ni\n\nmmmmmm");
    e.select(4, 4);
    const int x = e.caretRect(4).left;
    for (int at : { 8, 9, 14, 16 }) {
        e.move(TEXT_DOWN, false);
        CHECK(e.caret == at);
    }
    e.select(14, 14);
    CHECK(e.caretRect(14).left == x);
    for (int at : { 9, 8, 4, 0 }) {
        e.move(TEXT_UP, false);
        CHECK(e.caret == at);
    }
    e.move(TEXT_BOTTOM, false);
    e.move(TEXT_HOME, true);
    CHECK(e.from() == 10 && e.to() == 16);
    e.move(TEXT_TOP, true);
    CHECK(e.from() == 0 && e.to() == 16);
    RECT r[8];
    CHECK(e.selectionRects(r, 8) == 4 && r[0].left == 40 && r[1].top > r[0].top && r[2].right > r[2].left);
    CHECK(e.selectionRects(r, 2) == 2);
    e.select(0, 0);
    CHECK(e.selectionRects(r, 8) == 0);
    e.move(TEXT_END, false);
    CHECK(e.caret == 6 && e.hit(POINT{ r[1].left, r[1].top + 4 }) == 7);

    // More steps than it keeps: the oldest go, the rest still works.
    e.select(0, s.len);
    put(L"x");
    for (int i = 0; i < 250; i++) put(L"ab");
    int steps = 0;
    while (e.undo(false)) steps++;
    CHECK(steps == 99 && s.len == 1 + 2 * (250 - 99));
    while (e.undo(true)) steps--;
    CHECK(steps == 0 && s.len == 501);
    e.close();
    CHECK(!e.text);
    ShapeFree(&s);
}

static Shape MakeRect(int x0, int y0, int x1, int y1, DWORD color)
{
    Shape s = {};
    s.tool = TOOL_RECTANGLE;
    s.color = color;
    s.width = 2;
    const ITool* t = ToolById(TOOL_RECTANGLE);
    t->Begin(&s, POINT{ x0, y0 });
    t->Drag(&s, POINT{ x1, y1 });
    t->End(&s);
    ShapeUpdate(&s);
    return s;
}

// Document: add, modify, delete, undo and redo in order, and the redo tail is dropped
// after a new change.
static void TestDocUndo()
{
    Doc d = {};
    Shape a = MakeRect(0, 0, 10, 10, 0x111111);
    Shape b = MakeRect(20, 20, 30, 30, 0x222222);
    CHECK(DocAdd(&d, &a) && a.pts == nullptr);
    CHECK(DocAdd(&d, &b));
    CHECK(d.count == 2 && DocCanUndo(&d) && !DocCanRedo(&d));
    Shape before;
    CHECK(ShapeCopy(&before, &d.shapes[0]));
    ShapeOffset(&d.shapes[0], 5, 5);
    CHECK(DocModify(&d, 0, &before));
    CHECK(DocDelete(&d, 1));
    CHECK(d.count == 1 && d.shapes[0].pts[0].x == 5);
    RECT dirty = {};
    CHECK(DocUndo(&d, &dirty));   // delete undone
    CHECK(d.count == 2 && d.shapes[1].color == 0x222222);
    CHECK(DocUndo(&d, &dirty));   // move undone
    CHECK(d.shapes[0].pts[0].x == 0);
    CHECK(!IsRectEmpty(&dirty));
    CHECK(DocRedo(&d, &dirty));   // move again
    CHECK(d.shapes[0].pts[0].x == 5);
    CHECK(DocUndo(&d, &dirty) && DocUndo(&d, &dirty) && DocUndo(&d, &dirty));
    CHECK(d.count == 0 && !DocCanUndo(&d) && DocCanRedo(&d));
    Shape c = MakeRect(1, 1, 5, 5, 0x333333);
    CHECK(DocAdd(&d, &c));
    CHECK(!DocCanRedo(&d) && d.histCount == 1);   // the redo tail is gone
    CHECK(DocHitTest(&d, POINT{ 1, 3 }, 1) == 0);
    CHECK(DocHitTest(&d, POINT{ 3, 3 }, 0) == -1);   // inside an outline is a miss
    DocFree(&d);
}

// Export rendering: a shape is clipped to the image and lands at the right pixels.
static void TestRenderShapes()
{
    Image img;
    CHECK(ImageAlloc(&img, 50, 300));   // taller than one render band
    for (int i = 0; i < 50 * 300; i++) img.px[i] = 0xFF000000;
    Shape s = MakeRect(110, 200, 130, 620, 0xFF3B30);   // runs past the image bottom (549)
    POINT origin = { 100, 250 };
    CHECK(RenderShapes(&s, 1, &img, origin));
    CHECK((img.px[(260 - 250) * 50 + 10] & 0xFFFFFF) == 0xFF3B30);   // left edge, x 110
    CHECK((img.px[(260 - 250) * 50 + 20] & 0xFFFFFF) == 0);          // inside the outline
    CHECK((img.px[(540 - 250 - 1) * 50 + 10] & 0xFFFFFF) == 0xFF3B30);   // last row, band 2
    bool opaque = true;
    for (int i = 0; i < 50 * 300; i++) opaque = opaque && img.px[i] >> 24 == 0xFF;
    CHECK(opaque);   // the clipboard's bitmap carries alpha
    ShapeFree(&s);
    ImageFree(&img);
}

// A blur over an earlier shape blurs that shape too; a shape after the blur stays sharp.
static void TestBlurOverShapes()
{
    Image img;
    CHECK(ImageAlloc(&img, 40, 40));   // black, at virtual (0, 0)
    Shape sh[3] = {};
    sh[0] = MakeRect(0, 0, 39, 39, 0xFF0000);
    sh[0].filled = true;
    ShapeUpdate(&sh[0]);
    sh[1].tool = TOOL_BLUR;
    sh[1].effect = BLUR_MOSAIC;
    sh[1].width = 8;
    const ITool* blur = ToolById(TOOL_BLUR);
    blur->Begin(&sh[1], POINT{ 0, 0 });
    blur->Drag(&sh[1], POINT{ 39, 19 });
    blur->End(&sh[1]);
    ShapeUpdate(&sh[1]);
    sh[2] = MakeRect(20, 20, 39, 39, 0x00FF00);
    sh[2].filled = true;
    ShapeUpdate(&sh[2]);
    CHECK(RenderShapes(sh, 3, &img, POINT{ 0, 0 }));
    const DWORD red = img.px[10 * 40 + 10];   // red under the mosaic, still reddish
    CHECK((red >> 16 & 255) > (red >> 8 & 255) + 100 && (red >> 16 & 255) > (red & 255) + 100);
    CHECK((img.px[30 * 40 + 30] & 0xFFFFFF) == 0x00FF00);   // green after the blur, sharp
    for (Shape& x : sh) ShapeFree(&x);
    ImageFree(&img);
    EffectReset();
}

// A mosaic over another one shows what the lower one shows now: also after the selection, or a shape that only touches the
// lower one, has changed.
static void TestBlurOverBlur()
{
    struct : PixelSource {
        RECT sel = { 0, 0, kPadW, kPadH };
        void Read(const RECT& r, DWORD* out) const override
        {
            for (int y = r.top; y < r.bottom; y++)
                for (int x = r.left; x < r.right; x++) *out++ = x * 255 / kPadW << 16 | y * 255 / kPadH << 8;
        }
        RECT Bounds() const override { return sel; }
    } screen;
    Shape sh[3] = { MakeRect(100, 10, 175, 230, 0xFF0000), MakeRect(20, 10, 260, 230, 0), MakeRect(190, 10, 330, 230, 0) };
    sh[0].filled = true;
    for (int i = 1; i < 3; i++) {
        sh[i].tool = TOOL_BLUR;
        sh[i].width = 24;
        ShapeUpdate(&sh[i]);
    }
    auto draw = [&](DWORD* px) {
        static BYTE mask[kPadW * kPadH];
        ZeroMemory(px, sizeof(g_pad[0]));
        Canvas c;
        CHECK(CanvasInit(&c, px, kPadW, 0, 0, screen.sel, nullptr, mask, kPadW * kPadH));
        c.source = &screen;
        DrawShapes(sh, 3, &c);
        CHECK(!c.failed);
    };
    EffectReset();
    draw(g_pad[0]);
    for (int change = 0; change < 2; change++) {
        if (change) ShapeOffset(&sh[0], -60, 0);
        else screen.sel.left = 110;
        ShapeUpdate(&sh[0]);
        draw(g_pad[0]);
        EffectReset();
        draw(g_pad[1]);
        CHECK(!memcmp(g_pad[0], g_pad[1], sizeof(g_pad[0])));
        screen.sel.left = 0;
        draw(g_pad[0]);
    }
    for (Shape& x : sh) ShapeFree(&x);
    EffectReset();
}

// A shape that cannot be drawn stops the export: the picture could show what a mosaic was meant to hide.
static void TestRenderStops()
{
    Image img;
    CHECK(ImageAlloc(&img, 60, 40));
    Shape s = MakeRect(5, 5, 50, 30, 0xFF0000);
    CHECK(RenderShapes(&s, 1, &img, POINT{ 0, 0 }));
    s.tool = 99;   // no such tool
    CHECK(!RenderShapes(&s, 1, &img, POINT{ 0, 0 }));
    CHECK(RenderShapes(&s, 1, &img, POINT{ 500, 500 }));   // it is not in this picture
    // Under a mosaic, too: the mosaic would not have hidden it.
    Shape two[2] = { s, MakeRect(0, 0, 55, 35, 0) };
    two[1].tool = TOOL_BLUR;
    two[1].width = 12;
    ShapeUpdate(&two[1]);
    CHECK(!RenderShapes(two, 2, &img, POINT{ 0, 0 }));
    // The effect fails when its source does.
    struct Broken : TestSource {
        bool Failed() const override { return true; }
    } broken;
    CHECK(!EffectGet(&broken, RECT{ 100, 50, 108, 54 }, POINT{ 0, 0 }, BLUR_MOSAIC, 4));
    ShapeFree(&s);
    ShapeFree(&two[1]);
    ImageFree(&img);
    EffectReset();
}

static wchar_t g_dir[MAX_PATH];   // an empty folder in the temp folder, for one test

static void MakeDir(const wchar_t* sddl)
{
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    wsprintfW(g_dir, L"%sliteshot_unit_%lu", temp, GetCurrentProcessId());
    SECURITY_ATTRIBUTES sa = { sizeof(sa) };
    if (sddl) CHECK(ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl, SDDL_REVISION_1, &sa.lpSecurityDescriptor, nullptr));
    CHECK(CreateDirectoryW(g_dir, sddl ? &sa : nullptr));
    LocalFree(sa.lpSecurityDescriptor);
}

// Deletes the folder and returns how many files were in it.
static int DropDir()
{
    wchar_t p[MAX_PATH];
    WIN32_FIND_DATAW fd;
    int n = 0;
    wsprintfW(p, L"%s\\*", g_dir);
    HANDLE f = FindFirstFileW(p, &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            wsprintfW(p, L"%s\\%s", g_dir, fd.cFileName);
            CHECK(DeleteFileW(p));
            n++;
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    CHECK(RemoveDirectoryW(g_dir));
    return n;
}

static bool FileIs(const wchar_t* path, const char* want)
{
    char got[16] = {};
    DWORD n = 0;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    const bool ok = f != INVALID_HANDLE_VALUE && ReadFile(f, got, sizeof(got) - 1, &n, nullptr);
    CloseHandle(f);
    return ok && !strcmp(got, want);
}

static const wchar_t kNoNewFiles[] = L"D:(D;;0x2;;;WD)(A;;GA;;;WD)";   // a folder that only takes no new file

static void TestFiles()
{
    NameTokens t = {};
    wchar_t path[MAX_PATH], out[MAX_PATH];
    // The second page cannot be read, so the write fails halfway: what a full disk does.
    char* half = (char*)VirtualAlloc(nullptr, 0x20000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    DWORD old;
    CHECK(half && VirtualProtect(half + 0x10000, 0x10000, PAGE_NOACCESS, &old));

    MakeDir(nullptr);
    wsprintfW(path, L"%s\\a.png", g_dir);
    CHECK(SaveReplace(path, "one", 3) == ERROR_SUCCESS && FileIs(path, "one"));
    CHECK(SaveReplace(path, "two", 3) == ERROR_SUCCESS && FileIs(path, "two"));
    CHECK(SaveReplace(path, half, 0x20000) != ERROR_SUCCESS && FileIs(path, "two"));   // the old file is untouched
    SetFileAttributesW(path, FILE_ATTRIBUTE_READONLY);
    CHECK(SaveReplace(path, "six", 3) == ERROR_ACCESS_DENIED && FileIs(path, "two"));
    SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL);
    CHECK(SaveUnique(g_dir, L"b", &t, L"png", half, 0x20000, out, MAX_PATH) != ERROR_SUCCESS);
    CHECK(DropDir() == 1);   // no half-written or temporary file is left

    // Many files: still a free name, the next number, and a gap is as good.
    MakeDir(nullptr);
    for (int i = 1; i <= 300; i++) {
        wsprintfW(path, L"%s\\s%d.png", g_dir, i);
        CHECK(SaveReplace(path, "x", 1) == ERROR_SUCCESS);
    }
    CHECK(SaveUnique(g_dir, L"s{n}", &t, L"png", "x", 1, out, MAX_PATH) == ERROR_SUCCESS && wcsstr(out, L"\\s301.png"));
    wsprintfW(path, L"%s\\s4.png", g_dir);
    DeleteFileW(path);
    CHECK(SaveUnique(g_dir, L"s{n}", &t, L"png", "x", 1, out, MAX_PATH) == ERROR_SUCCESS && wcsstr(out, L"\\s4.png"));
    CHECK(DropDir() == 301);

    MakeDir(kNoNewFiles);
    CHECK(SaveUnique(g_dir, L"s", &t, L"png", "x", 1, out, MAX_PATH) == ERROR_ACCESS_DENIED);
    wsprintfW(path, L"%s\\a.png", g_dir);
    CHECK(SaveReplace(path, "x", 1) == ERROR_ACCESS_DENIED);
    CHECK(DropDir() == 0);
    VirtualFree(half, 0, MEM_RELEASE);
}

static FinishResult g_result;
static int g_finished;

static void OnFinished(const FinishResult& r)
{
    g_result = r;
    g_finished++;
}

static HANDLE g_held, g_letGo;

static DWORD WINAPI HoldClipboard(void*)
{
    CHECK(OpenClipboard(nullptr));
    SetEvent(g_held);
    WaitForSingleObject(g_letGo, INFINITE);
    CloseClipboard();
    return 0;
}

// The end of a capture, on the clipboard of a window station of our own (main).
static void TestFinish()
{
    static Settings s;
    SettingsDefaults(&s);
    NameTokens t = {};
    t.time.wYear = 2026;
    auto finish = [&](bool save) {
        Image img;
        CHECK(ImageAlloc(&img, 64, 32));
        for (int i = 0; i < 64 * 32; i++) img.px[i] = 0xFF123456;
        g_finished = 0;
        FinishStart(&img, &s, save, nullptr, t, OnFinished);
    };
    const UINT png = RegisterClipboardFormatW(L"PNG");
    auto pasted = [&] {   // the PNG on the clipboard is the picture
        UINT w = 0, h = 0;
        DWORD px = 0;
        CHECK(OpenClipboard(nullptr));
        HANDLE mem = GetClipboardData(png);
        EncodedImage e = { mem, mem ? GlobalSize(mem) : 0 };
        const bool ok = mem && DecodeSize(&e, &w, &h, &px) && w == 64 && h == 32 && (px & 0xFFFFFF) == 0x123456;
        CloseClipboard();
        return ok;
    };

    MakeDir(nullptr);
    lstrcpyW(s.folder, g_dir);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    finish(false);
    CHECK(IsClipboardFormatAvailable(CF_DIBV5) && IsClipboardFormatAvailable(png) && !g_finished);
    CHECK(pasted());   // somebody who pastes at once gets the PNG as well
    FinishWait();
    CHECK(g_finished == 1 && g_result.clip == CLIP_OK && !g_result.saved && g_result.error == S_OK && !g_result.path[0]);
    finish(true);
    FinishWait();
    CHECK(g_result.clip == CLIP_OK && g_result.saved && !g_result.rescued && wcsstr(g_result.path, L"LiteShot_2026"));
    CHECK(pasted());   // after its owner window is gone
    finish(false);
    CHECK(OpenClipboard(nullptr) && EmptyClipboard() && CloseClipboard());   // something else was copied meanwhile
    FinishWait();
    CHECK(g_result.clip == CLIP_OK && !IsClipboardFormatAvailable(png));
    CHECK(DropDir() == 1);

    // Another program holds the clipboard: the picture goes to the folder instead.
    MakeDir(nullptr);
    g_held = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_letGo = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE thread = CreateThread(nullptr, 0, HoldClipboard, nullptr, 0, nullptr);
    WaitForSingleObject(g_held, INFINITE);
    finish(false);
    SetEvent(g_letGo);
    FinishWait();
    CHECK(g_result.clip == CLIP_BUSY && g_result.saved && g_result.rescued);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    CHECK(DropDir() == 1);

    // A folder that takes no files: copied, and the result says that it was not saved.
    MakeDir(kNoNewFiles);
    finish(true);
    FinishWait();
    CHECK(g_result.clip == CLIP_OK && !g_result.saved && g_result.error == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED));
    CHECK(!lstrcmpW(g_result.path, g_dir));
    CHECK(DropDir() == 0);
    CoUninitialize();
}

// The hotkey pressed twice: the second capture process gets no lock and leaves.
static void TestCaptureLock()
{
    HANDLE a = CaptureLock();
    if (!a) {
        printf("a capture is open: lock not tested\n");
        return;
    }
    CHECK(!CaptureLock());
    CHECK(!CaptureLock());
    CaptureUnlock(a);
    a = CaptureLock();   // at once, although the first process may still be saving
    CHECK(a);
    CaptureUnlock(a);
}

static WORD ToHalf(float f)
{
    unsigned u;
    f *= 0x1p-112f;
    memcpy(&u, &f, 4);
    return (WORD)((u + 0x1000) >> 13);
}

static void TestHdr()
{
    // Everything an SDR program shows keeps its exact color, however bright the monitor shows SDR white.
    for (float white : { 1.0f, 2.5f, 6.0f }) {
        WORD in[256 * 4];
        DWORD out[256];
        for (int v = 0; v < 256; v++) {
            const float s = v / 255.0f, linear = s <= 0.04045f ? s / 12.92f : powf((s + 0.055f) / 1.055f, 2.4f);
            for (int k = 0; k < 3; k++) in[4 * v + k] = ToHalf(linear * white);
            in[4 * v + 3] = ToHalf(1);
        }
        HdrToSdr(in, 256, white, out);
        bool exact = true;
        for (int v = 0; v < 256; v++) exact = exact && (out[v] & 0xFFFFFF) == (DWORD)(v * 0x010101);
        CHECK(exact);
    }
    // A bright film: the lights stay apart, white makes room for them, dark parts do not change.
    WORD film[100 * 4];
    DWORD out[100];
    for (int i = 0; i < 100; i++)
        for (int k = 0; k < 3; k++) film[4 * i + k] = ToHalf(i < 50 ? 0.2f : i < 60 ? 1.0f : i < 80 ? 2.0f : 8.0f);
    HdrToSdr(film, 100, 1.0f, out);
    const DWORD dark = out[0] & 255, paper = out[55] & 255, light = out[70] & 255, sun = out[90] & 255;
    CHECK(dark == 124 && paper > 224 && paper < light && light < sun && sun == 255);
}

int main()
{
    // The clipboard tests must not touch the clipboard of the person who builds: every window station has its own.
    HWINSTA station = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
    CHECK(station && SetProcessWindowStation(station));
    HDESK desk = station ? CreateDesktopW(L"liteshot_tests", nullptr, nullptr, 0, GENERIC_ALL, nullptr) : nullptr;
    CHECK(desk && SetThreadDesktop(desk));
    if (g_failures) return g_failures;
    TestIniRead();
    TestIniUtf8();
    TestIniWrite();
    TestIniFileRoundTrip();
    TestSettingsAgree();
    TestLook();
    TestSettingsEmpty();
    TestSettingsInvalid();
    TestHotkeys();
    TestFilePattern();
    TestCrop();
    TestEncodeAndSave();
    TestColors();
    TestPrefix();
    TestEffects();
    TestMosaicHides();
    TestCanvas();
    TestCanvasMasks();
    TestSnap();
    TestPolygon();
    TestMarks();
    TestPenTail();
    TestText();
    TestTextEdit();
    TestDocUndo();
    TestRenderShapes();
    TestBlurOverShapes();
    TestBlurOverBlur();
    TestRenderStops();
    TestFiles();
    TestFinish();
    TestCaptureLock();
    TestHdr();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures;
}
