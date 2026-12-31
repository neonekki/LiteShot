// The look every LiteShell program shares: Windows' light or dark mode (or OLED black), one accent,
// one animation switch, and the Fluent colors for them.
//
// The suite's part is %APPDATA%\LiteShell\settings.ini, which only the Hub writes:
//   [appearance]
//   theme=windows|oled          oled is black in Windows' light mode too
//   accent=windows|#RRGGBB
//   animations=true|false       Windows' own "off" always wins
// Materials (acrylic, mica, solid) are each app's own setting.
//
// Plain Win32 and header only, so Lited and the taskbar DLL can use it. Link advapi32 and user32.
#pragma once
#include "ini_values.h"
#include <math.h>

// Windows has two modes. Start and the taskbar follow the system one, windows follow the app one.
enum LiteMode { LITE_MODE_SYSTEM, LITE_MODE_APP };

struct LiteMaterial {        // an acrylic recipe, and the opaque color that replaces it
    unsigned tint;           // 0xRRGGBB
    float tintOpacity, luminosity;
    unsigned solid;          // 0xRRGGBB
};

struct LiteColors {          // 0xAARRGGBB, WinUI's values except where OLED black needs its own
    unsigned text, text2, text3, textDisabled;
    unsigned hover, pressed;                                     // rows and icon buttons
    unsigned control, controlHover, controlPressed, controlStroke, controlEdge, controlStrong, field;
    unsigned card, cardStroke, layer, divider;
    unsigned panelStroke, flyoutStroke;
    unsigned focusOuter, focusInner;
    unsigned critical, caution, success;
    LiteMaterial panel, flyout;                                  // flyout: menus, tooltips, toolbars
};

struct LiteLook {
    bool light, oled, highContrast;
    bool transparency;       // false: every material is its solid color
    bool animations;         // false: everything lands at once
    unsigned accent;         // 0xRRGGBB: fills, the selection bar
    unsigned accentText;     // 0xRRGGBB: links and colored text
    unsigned onAccent;       // 0xRRGGBB: text on an accent fill
    LiteColors c;
};

static constexpr LiteColors kLiteDark = {
    0xFFFFFFFF, 0xC5FFFFFF, 0x87FFFFFF, 0x5DFFFFFF,
    0x0FFFFFFF, 0x0AFFFFFF,
    0x0FFFFFFF, 0x15FFFFFF, 0x08FFFFFF, 0x12FFFFFF, 0x18FFFFFF, 0x8BFFFFFF, 0xB31E1E1E,
    0x0DFFFFFF, 0x19000000, 0x09FFFFFF, 0x15FFFFFF,
    0x66757575, 0x33000000,
    0xFFFFFFFF, 0xB3000000,
    0xFFFF99A4, 0xFFFCE100, 0xFF6CCB5F,
    { 0x202020, .5f, .96f, 0x1C1C1C }, { 0x2C2C2C, .15f, .96f, 0x2C2C2C },
};
static constexpr LiteColors kLiteLight = {
    0xE4000000, 0x9E000000, 0x72000000, 0x5C000000,
    0x09000000, 0x06000000,
    0xB3FFFFFF, 0x80F9F9F9, 0x4DF9F9F9, 0x0F000000, 0x29000000, 0x72000000, 0xFFFFFFFF,
    0xB3FFFFFF, 0x0F000000, 0x40FFFFFF, 0x0F000000,
    0x66757575, 0x0F000000,
    0xE4000000, 0xB3FFFFFF,
    0xFFC42B1C, 0xFF9D5D00, 0xFF0F7B0F,
    { 0xF3F3F3, 0.f, .9f, 0xEEEEEE }, { 0xFCFCFC, 0.f, .85f, 0xF9F9F9 },
};
// Microsoft has no OLED theme. Shadows do not show on black, so strokes carry the edges, and hover is a little stronger.
static constexpr LiteColors kLiteOled = {
    0xFFFFFFFF, 0xC5FFFFFF, 0x87FFFFFF, 0x5DFFFFFF,
    0x18FFFFFF, 0x0FFFFFFF,
    0x0FFFFFFF, 0x15FFFFFF, 0x08FFFFFF, 0x18FFFFFF, 0x18FFFFFF, 0x8BFFFFFF, 0xFF000000,
    0x0DFFFFFF, 0x15FFFFFF, 0x0DFFFFFF, 0x1EFFFFFF,
    0x66757575, 0x66757575,
    0xFFFFFFFF, 0xB3000000,
    0xFFFF99A4, 0xFFFCE100, 0xFF6CCB5F,
    { 0x000000, .5f, .8f, 0x000000 }, { 0x0A0A0A, .5f, .85f, 0x141414 },
};

// ---- color math, all on 0xRRGGBB

inline unsigned LiteMix(unsigned a, unsigned b, float t)
{
    unsigned out = 0;
    for (int s = 0; s <= 16; s += 8) {
        const float x = (float)((a >> s) & 255), y = (float)((b >> s) & 255);
        out |= (unsigned)(x + (y - x) * t + .5f) << s;
    }
    return out;
}

inline float LiteLuminance(unsigned rgb)
{
    float ch[3];
    for (int i = 0; i < 3; i++) {
        const float v = ((rgb >> (8 * i)) & 255) / 255.f;
        ch[i] = v <= .03928f ? v / 12.92f : powf((v + .055f) / 1.055f, 2.4f);
    }
    return .2126f * ch[2] + .7152f * ch[1] + .0722f * ch[0];
}

inline float LiteContrast(unsigned a, unsigned b)
{
    const float x = LiteLuminance(a), y = LiteLuminance(b);
    return x > y ? (x + .05f) / (y + .05f) : (y + .05f) / (x + .05f);
}

// Lightens (on a dark surface) or darkens (on a light one) until text in this color reads on it, 4.5:1.
inline unsigned LiteReadable(unsigned rgb, unsigned on, bool light)
{
    unsigned out = rgb;
    for (int i = 1; i <= 10 && LiteContrast(out, on) < 4.5f; i++) out = LiteMix(rgb, light ? 0x000000 : 0xFFFFFF, i / 10.f);
    return out;
}

// ---- Windows' settings

inline DWORD LiteRegDword(const wchar_t* key, const wchar_t* name, DWORD fallback)
{
    DWORD v = 0, size = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS ? v : fallback;
}

inline bool LiteWindowsLight(LiteMode mode)
{
    return LiteRegDword(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        mode == LITE_MODE_SYSTEM ? L"SystemUsesLightTheme" : L"AppsUseLightTheme", mode == LITE_MODE_APP) != 0;
}

// One of Windows' accent shades. palette: Explorer\Accent's AccentPalette, RGBA from Light3 (0) over the accent (3) to
// Dark3 (6); null when absent. Windows leaves shades it never worked out at zero, which would paint black: those come from
// base, DWM's accent (0 when absent).
inline unsigned LiteAccentShade(const BYTE* palette, unsigned base, int shade, unsigned on, bool light)
{
    const BYTE* p = palette ? palette + shade * 4 : nullptr;
    unsigned rgb = p ? (unsigned)p[0] << 16 | (unsigned)p[1] << 8 | p[2] : 0;
    if (!rgb && (!base || base == 0x0078D4)) rgb = light ? 0x005FB8 : 0x60CDFF;   // Windows' default blue, as WinUI shades it
    return LiteReadable(rgb ? rgb : base, on, light);
}

inline bool LiteSuiteSettingsFile(wchar_t* out, DWORD cch)
{
    const DWORD n = ExpandEnvironmentStringsW(L"%APPDATA%\\LiteShot\\settings.ini", out, cch);
    return n && n <= cch && out[0] != L'%';
}

// True when a window should call LiteLookLoad again. Lited tells the others about changes to the suite's own file.
inline bool LiteLookChanged(UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_SYSCOLORCHANGE || msg == WM_DWMCOLORIZATIONCOLORCHANGED) return true;
    return msg == WM_SETTINGCHANGE && (wp == SPI_SETCLIENTAREAANIMATION || wp == SPI_SETHIGHCONTRAST ||
                                       (lp && !lstrcmpiW((const wchar_t*)lp, L"ImmersiveColorSet")));
}

inline void LiteLookLoad(LiteMode mode, LiteLook* out)
{
    HIGHCONTRASTW hc = { sizeof hc };
    out->highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);

    BOOL windowsAnimates = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &windowsAnimates, 0);

    if (out->highContrast) {
        // A contrast theme replaces every color with the system's own: skip settings.ini & Personalize/Accent registry reads.
        auto sys = [](int i) {
            const COLORREF c = GetSysColor(i);
            return (unsigned)GetRValue(c) << 16 | (unsigned)GetGValue(c) << 8 | GetBValue(c);
        };
        const unsigned back = sys(COLOR_WINDOW), text = 0xFF000000 | sys(COLOR_WINDOWTEXT), a = 0xFF000000;
        LiteColors& c = out->c;
        out->oled = out->transparency = false;
        out->animations = windowsAnimates != FALSE;
        out->light = LiteLuminance(back) > .5f;
        out->accent = sys(COLOR_HIGHLIGHT);
        out->onAccent = sys(COLOR_HIGHLIGHTTEXT);
        out->accentText = sys(COLOR_HOTLIGHT);
        c.text = c.text2 = c.text3 = c.controlStrong = c.controlStroke = c.controlEdge = c.cardStroke = c.divider = text;
        c.panelStroke = c.flyoutStroke = c.focusOuter = c.critical = c.caution = c.success = text;
        c.textDisabled = a | sys(COLOR_GRAYTEXT);
        c.hover = c.pressed = c.controlHover = c.controlPressed = a | out->accent;   // text on these is onAccent
        c.control = c.field = c.card = c.layer = c.focusInner = a | back;
        c.panel = c.flyout = { back, 1.f, 1.f, back };
        return;
    }

    bool oled = false, animations = true, custom = false;
    int blurStrength = 62;
    unsigned accent = 0;
    wchar_t path[MAX_PATH], v[16];
    if (LiteSuiteSettingsFile(path, MAX_PATH)) {
        IniDoc d;
        IniInit(&d);
        if (IniLoadFile(&d, path) == INI_OK) {
            oled = IniGet(&d, L"appearance", L"theme", v, 16) && !lstrcmpiW(v, L"oled");
            custom = IniGetColor(&d, L"appearance", L"accent", &accent);
            IniGetBool(&d, L"appearance", L"animations", &animations);
            IniGetInt(&d, L"appearance", L"blur_strength", 0, 100, &blurStrength);
        }
        IniFree(&d);
    }

    // Open Personalize once for both light/dark mode and transparency.
    bool winLight = mode == LITE_MODE_APP, transparency = true;
    HKEY pers = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_QUERY_VALUE, &pers) == ERROR_SUCCESS) {
        DWORD val = 0, sz = sizeof val;
        if (!oled && RegQueryValueExW(pers, mode == LITE_MODE_SYSTEM ? L"SystemUsesLightTheme" : L"AppsUseLightTheme", nullptr, nullptr, (BYTE*)&val, &sz) == ERROR_SUCCESS)
            winLight = val != 0;
        sz = sizeof val;
        if (RegQueryValueExW(pers, L"EnableTransparency", nullptr, nullptr, (BYTE*)&val, &sz) == ERROR_SUCCESS)
            transparency = val != 0;
        RegCloseKey(pers);
    }

    out->oled = oled;
    out->light = !oled && winLight;
    out->c = oled ? kLiteOled : out->light ? kLiteLight : kLiteDark;
    {
        const float s = blurStrength / 100.f;
        out->c.panel.luminosity = s;
        out->c.panel.tintOpacity = out->light ? 0.f : .5f * s;
        out->c.flyout.luminosity = s + (1.f - s) * .2f;
        out->c.flyout.tintOpacity = out->light ? 0.f : .35f * s;
    }
    out->animations = animations && windowsAnimates;
    out->transparency = transparency;

    const unsigned on = out->c.panel.solid;
    if (custom) {
        out->accent = out->accentText = LiteReadable(accent, on, out->light);
    } else {
        BYTE pal[32];
        DWORD size = sizeof pal;
        const bool have = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", L"AccentPalette",
                                       RRF_RT_REG_BINARY, nullptr, pal, &size) == ERROR_SUCCESS && size == sizeof pal;
        const int sMain = out->light ? 4 : 1, sText = out->light ? 5 : 0;
        auto shadeRgb = [&](int shade) -> unsigned {
            if (!have) return 0;
            const BYTE* p = pal + shade * 4;
            return (unsigned)p[0] << 16 | (unsigned)p[1] << 8 | p[2];
        };
        unsigned base = 0;
        if (!shadeRgb(sMain) || !shadeRgb(sText)) {   // only query DWM AccentColor if palette missed a shade
            const DWORD abgr = LiteRegDword(L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", 0);
            base = (abgr & 255) << 16 | (abgr & 0xFF00) | (abgr >> 16 & 255);
        }
        out->accent = LiteAccentShade(have ? pal : nullptr, base, sMain, on, out->light);
        out->accentText = LiteAccentShade(have ? pal : nullptr, base, sText, on, out->light);
    }
    out->onAccent = LiteContrast(out->accent, 0x000000) > LiteContrast(out->accent, 0xFFFFFF) ? 0x000000 : 0xFFFFFF;
}
