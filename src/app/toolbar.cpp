#include "app/toolbar.h"
#include <math.h>

// ---- the fonts on this PC, read when their list first opens ----

struct FontName {
    wchar_t name[LF_FACESIZE];
    bool symbol;             // a symbol font: its row is drawn in the UI font
};
static const int kMaxFonts = 4096;   // raw entries; a face repeats once per character set
static FontName* g_names;
static int g_nameCount;

static int CALLBACK OnFont(const LOGFONTW* lf, const TEXTMETRICW* tm, DWORD type, LPARAM)
{
    if (lf->lfFaceName[0] == L'@' || g_nameCount >= kMaxFonts) return 1;   // @: vertical variants
    FontName& f = g_names[g_nameCount++];
    lstrcpynW(f.name, lf->lfFaceName, LF_FACESIZE);
    // No Latin letters inside: Segoe Fluent Icons says so only in its Unicode ranges, not in its character set.
    f.symbol = !(type & TRUETYPE_FONTTYPE) || !(((const NEWTEXTMETRICEXW*)tm)->ntmFontSig.fsUsb[0] & 1);
    return 1;
}

static void ReadFonts()
{
    if (g_names) return;
    g_names = (FontName*)HeapAlloc(GetProcessHeap(), 0, kMaxFonts * sizeof(FontName));
    if (!g_names) return;
    HDC dc = GetDC(nullptr);
    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW(dc, &lf, OnFont, 0, 0);
    ReleaseDC(nullptr, dc);
    // Shell sort by name, then drop repeats.
    for (int gap = g_nameCount / 2; gap > 0; gap /= 2)
        for (int i = gap; i < g_nameCount; i++) {
            FontName t = g_names[i];
            int j = i;
            for (; j >= gap && lstrcmpiW(g_names[j - gap].name, t.name) > 0; j -= gap) g_names[j] = g_names[j - gap];
            g_names[j] = t;
        }
    int n = 0;
    for (int i = 0; i < g_nameCount; i++) {
        if (n > 0 && !lstrcmpiW(g_names[n - 1].name, g_names[i].name)) {
            g_names[n - 1].symbol = g_names[n - 1].symbol && g_names[i].symbol;
            continue;
        }
        g_names[n++] = g_names[i];
    }
    g_nameCount = n;
}

struct ShadeCache {
    DWORD* px;
    int w, h;
    float key;   // hue for spectrum, 0 for hue bar / wheel
};
static ShadeCache g_specCache, g_hueCache, g_wheelCache;

static void FreeShadeCache(ShadeCache& c)
{
    if (c.px) HeapFree(GetProcessHeap(), 0, c.px);
    ZeroMemory(&c, sizeof(c));
}

void ToolbarFree()
{
    if (g_names) HeapFree(GetProcessHeap(), 0, g_names);
    g_names = nullptr;
    g_nameCount = 0;
    FreeShadeCache(g_specCache);
    FreeShadeCache(g_hueCache);
    FreeShadeCache(g_wheelCache);
}

static const int kSizes[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 48, 56, 64, 72, 96, 128, 200 };
static const int kSizeCount = ARRAYSIZE(kSizes);

const wchar_t* FontAt(int row) { return row >= 0 && row < g_nameCount ? g_names[row].name : L""; }
int SizeAt(int row) { return row >= 0 && row < kSizeCount ? kSizes[row] : 0; }

int SizeStep(int size, int dir)
{
    if (dir > 0) {
        for (int s : kSizes)
            if (s > size) return s;
        return kSizes[kSizeCount - 1];
    }
    for (int i = kSizeCount - 1; i >= 0; i--)
        if (kSizes[i] < size) return kSizes[i];
    return kSizes[0];
}

// ---- layout ----

static int S(const Panel* p, int px) { return MulDiv(px, (int)p->dpi, 96); }

static Item g_old[kMaxItems];   // a panel's items before it was built again, for their fades
static int g_oldCount;

static void Begin(Panel* p)
{
    g_oldCount = p->count;
    CopyMemory(g_old, p->items, p->count * sizeof(Item));
    ZeroMemory(p->items, sizeof(p->items));
    p->count = 0;
}

static Item* Add(Panel* p, int id, int look, int x, int y, int w, int h, wchar_t glyph = 0, const wchar_t* text = L"",
                 const wchar_t* keys = L"")
{
    Item* it = &p->items[p->count < kMaxItems - 1 ? p->count++ : p->count];
    it->id = id;
    it->look = look;
    it->glyph = glyph;
    SetRect(&it->r, x, y, x + w, y + h);
    const bool shown = look == LOOK_LABEL || look == LOOK_ACCENT || look == LOOK_COMBO || look == LOOK_ROW;
    if (shown) lstrcpynW(it->text, text, ARRAYSIZE(it->text));
    else lstrcpynW(it->name, text, ARRAYSIZE(it->name));
    lstrcpynW(it->keys, keys, ARRAYSIZE(it->keys));
    for (int i = 0; id && i < g_oldCount; i++)
        if (g_old[i].id == id) {
            it->hot = g_old[i].hot;
            it->down = g_old[i].down;
        }
    return it;
}

static void Finish(Panel* p, int w, int h)
{
    SetRect(&p->box, 0, 0, w, h);
    p->stale = true;
}

void PanelMove(Panel* p, int x, int y)
{
    const int dx = x - p->box.left, dy = y - p->box.top;
    OffsetRect(&p->box, dx, dy);
    for (int i = 0; i < p->count; i++) OffsetRect(&p->items[i].r, dx, dy);
    p->stale = p->stalePlate = true;
}

static const wchar_t kRegion = 0xF407, kWindow = 0xF7ED, kFull = 0xE9A6, kMonitor = 0xE7F4, kClose = 0xE711, kDown = 0xE70D;

void CaptureBarBuild(Panel* p, const UiState& st, int maxWidth)
{
    Begin(p);
    static const struct { int id, mode; wchar_t glyph; const wchar_t *text, *key; } kModes[3] = {
        { UI_REGION, MODE_REGION, kRegion, L"Region", L"R" },
        { UI_WINDOW, MODE_WINDOW, kWindow, L"Window", L"W" },
        { UI_FULL, MODE_FULLSCREEN, kFull, L"Full screen", L"F" },
    };
    const int pad = S(p, 4), h = S(p, 40);
    int w[3], total = 2 * pad + S(p, 32) + S(p, 9) + h;
    for (int i = 0; i < 3; i++) total += w[i] = S(p, 48) + UiWidth(kModes[i].text, 14, UI_TEXT, p->dpi);
    const bool labels = total <= maxWidth;   // large text on a narrow monitor: icons with tooltips
    int x = pad;
    for (int i = 0; i < 3; i++) {
        const int iw = labels ? w[i] : h;
        Add(p, kModes[i].id, labels ? LOOK_LABEL : LOOK_BUTTON, x, pad, iw, h, kModes[i].glyph, kModes[i].text, kModes[i].key)
            ->on = st.mode == kModes[i].mode;
        x += iw;
    }
    Add(p, UI_FULL_MENU, LOOK_CHEVRON, x, pad, S(p, 32), h, kDown, L"Choose a monitor")->opens = true;
    x += S(p, 32);
    Add(p, UI_NONE, LOOK_LINE, x, pad, S(p, 9), h);
    x += S(p, 9);
    Add(p, UI_CLOSE, LOOK_CLOSE, x, pad, h, h, kClose, L"Close", L"Esc");
    Finish(p, x + h + pad, h + 2 * pad);
}

static wchar_t ToolGlyph(int tool)
{
    return tool == TOOL_SELECT ? 0xE8B0 : tool == TOOL_PEN ? 0xE70F : tool == TOOL_RECTANGLE ? 0xE739 :
           tool == TOOL_ARROW ? 0xE8AD : tool == TOOL_TEXT ? 0xE8D2 : 0xE727;
}

static Item* AddTool(Panel* p, int tool, const wchar_t* name, wchar_t key, int x, int y, int w, int now)
{
    const wchar_t keys[2] = { key, 0 };
    Item* it = Add(p, UI_TOOL + tool, LOOK_BUTTON, x, y, w, w, ToolGlyph(tool), name, keys);
    it->on = tool == now;
    return it;
}

// The options of the current tool, from x on. Returns their width.
static int Options(Panel* p, const UiState& st, int x, int y)
{
    const int h = S(p, 40), from = x, tool = st.inkFor;
    if (tool == TOOL_TEXT) {
        wchar_t size[8];
        wsprintfW(size, L"%d", st.text.size);
        Item* it = Add(p, UI_FONT, LOOK_COMBO, x, y, S(p, 144), h, kDown, st.text.face);
        lstrcpyW(it->name, L"Font");
        it->opens = true;
        x += S(p, 144) + S(p, 4);
        it = Add(p, UI_FONT_SIZE, LOOK_COMBO, x, y, S(p, 68), h, kDown, size);
        lstrcpyW(it->name, L"Text size");
        it->opens = true;
        x += S(p, 68) + S(p, 4);
        Add(p, UI_BOLD, LOOK_BUTTON, x, y, h, h, 0xE8DD, L"Bold", L"Ctrl+B")->on = st.text.bold;
        Add(p, UI_ITALIC, LOOK_BUTTON, x + h, y, h, h, 0xE8DB, L"Italic", L"Ctrl+I")->on = st.text.italic;
        Add(p, UI_UNDERLINE, LOOK_BUTTON, x + 2 * h, y, h, h, 0xE8DC, L"Underline", L"Ctrl+U")->on = st.text.underline;
        x += 3 * h;
    }
    if (tool != TOOL_BLUR && tool != TOOL_SELECT) {
        Item* it = Add(p, UI_INK, LOOK_INK, x, y, S(p, 60), h, kDown, tool == TOOL_TEXT ? L"Color" : L"Color and thickness");
        it->opens = true;
        x += S(p, 60);
    }
    return x - from;
}

void EditBarBuild(Panel* p, const UiState& st, const Settings& s, int maxWidth)
{
    // What gives way when the monitor is too narrow: the Copy label, then Mode, Undo and Redo go into More, then the
    // options get a row of their own.
    for (int level = 0; level < 4; level++) {
        if (!level) Begin(p);
        ZeroMemory(p->items, sizeof(p->items));
        p->count = 0;
        const int pad = S(p, 4), h = S(p, 40), line = S(p, 9);
        int x = pad;
        auto divide = [&] {
            Add(p, UI_NONE, LOOK_LINE, x, pad, line, h);
            x += line;
        };
        if (level < 2) {
            const wchar_t glyph = st.mode == MODE_WINDOW ? kWindow : st.mode == MODE_FULLSCREEN ? kFull : kRegion;
            Item* it = Add(p, UI_MODE_MENU, LOOK_BUTTON, x, pad, S(p, 52), h, glyph, L"New capture");
            it->opens = true;
            x += S(p, 52);
            divide();
        }
        AddTool(p, TOOL_SELECT, L"Select", L'V', x, pad, h, st.tool);
        x += h;
        for (int i = 0; i < ToolCount(); i++, x += h) {
            const ITool* t = ToolAt(i);
            AddTool(p, t->Id(), t->Id() == TOOL_BLUR ? L"Hide" : t->Name(), t->Key(), x, pad, h, st.tool);
        }
        divide();
        const int options = level < 3 ? Options(p, st, x, pad) : 0;
        if (options) {
            x += options;
            divide();
        }
        if (level < 2) {
            Add(p, UI_UNDO, LOOK_BUTTON, x, pad, h, h, 0xE7A7, L"Undo", L"Ctrl+Z")->off = !st.canUndo;
            Add(p, UI_REDO, LOOK_BUTTON, x + h, pad, h, h, 0xE7A6, L"Redo", L"Ctrl+Y")->off = !st.canRedo;
            x += 2 * h;
        } else {
            Add(p, UI_MORE, LOOK_BUTTON, x, pad, h, h, 0xE712, L"More")->opens = true;
            x += h;
        }
        divide();
        Add(p, UI_SAVE, LOOK_BUTTON, x, pad, h, h, 0xE74E, L"Save", L"Ctrl+S");
        Add(p, UI_SAVE_MENU, LOOK_CHEVRON, x + h, pad, S(p, 24), h, kDown, L"More ways to save")->opens = true;
        x += h + S(p, 24) + S(p, 4);
        const wchar_t* copy = st.copied ? L"Copied" : L"Copy";
        const int wide = S(p, 44) + (level ? 0 : UiWidth(L"Copied", 14, UI_TEXT, p->dpi));   // as wide for both words
        Item* it = Add(p, UI_COPY, LOOK_ACCENT, x, pad, level ? S(p, 44) : wide, h, st.copied ? 0xE73E : 0xE8C8,
                       level ? L"" : copy, L"Ctrl+C");
        const bool saves = s.autoSave || (s.onConfirm & ACTION_SAVE);
        lstrcpyW(it->name, st.copied ? L"Copied" : saves ? L"Copy and save" : L"Copy");
        x += (level ? S(p, 44) : wide) + S(p, 4);
        Add(p, UI_CLOSE, LOOK_CLOSE, x, pad, h, h, kClose, L"Close", L"Esc");
        x += h + pad;
        int rows = 1;
        if (level == 3) {
            const int from = p->count, w = Options(p, st, 0, pad + h + S(p, 4));
            for (int i = from; i < p->count; i++) OffsetRect(&p->items[i].r, (x - w) / 2, 0);
            rows = w ? 2 : 1;
        }
        Finish(p, x, rows * h + (rows - 1) * S(p, 4) + 2 * pad);
        if (x <= maxWidth) return;
    }
}

// ---- flyouts ----

// The menus' rows, wide enough for the widest text. glyph 0 with id 0 is a dividing line.
struct MenuRow {
    int id;
    wchar_t glyph;
    const wchar_t *text, *detail;
    bool on, off;
};

static void Menu(Panel* p, const MenuRow* rows, int n)
{
    const int pad = S(p, 4), h = S(p, 36);
    int tw = 0, dw = 0, y = pad;
    for (int i = 0; i < n; i++) {
        const int t = UiWidth(rows[i].text, 14, UI_TEXT, p->dpi), d = UiWidth(rows[i].detail, 12, UI_TEXT, p->dpi);
        tw = t > tw ? t : tw;
        dw = d > dw ? d : dw;
    }
    const int w = S(p, 40) + tw + (dw ? S(p, 32) + dw : 0) + S(p, 16);
    for (int i = 0; i < n; i++) {
        const MenuRow& m = rows[i];
        const int rh = m.id ? h : S(p, 9);
        Item* it = Add(p, m.id, m.id ? LOOK_ROW : LOOK_LINE, pad, y, w, rh, m.glyph, m.text, m.detail);
        it->on = m.on;
        it->off = m.off;
        y += rh;
    }
    Finish(p, w + 2 * pad, y + pad);
}

static int Screens(MenuRow* out, wchar_t (*text)[24], const UiState& st, const MonitorFrame* frames, int count)
{
    int n = 0;
    out[n++] = { UI_SCREEN, kFull, count > 1 ? L"This monitor" : L"Full screen", L"F", count == 1 && st.mode == MODE_FULLSCREEN };
    if (count == 1) return n;
    for (int i = 0; i < count; i++) {
        const RECT& r = frames[i].rc;
        wsprintfW(text[2 * i], L"Monitor %d", i + 1);
        wsprintfW(text[2 * i + 1], L"%d \x00D7 %d", r.right - r.left, r.bottom - r.top);
        out[n++] = { UI_SCREEN + 1 + i, kMonitor, text[2 * i], text[2 * i + 1] };
    }
    out[n++] = { UI_SCREEN + 1 + count, 0xE8A9, L"All monitors", L"" };
    return n;
}

static void List(Flyout* f, const UiState& st)
{
    Panel* p = &f->p;
    const bool fonts = f->kind == FLY_FONTS;
    if (fonts) ReadFonts();
    f->total = fonts ? g_nameCount : kSizeCount;
    const int pad = S(p, 4), h = S(p, 36), w = fonts ? S(p, 280) : S(p, 100), fit = (f->room - 2 * pad) / h;
    f->rows = fit < 1 ? 1 : fit < 10 ? fit : 10;
    if (f->rows > f->total) f->rows = f->total;
    if (f->first > f->total - f->rows) f->first = f->total - f->rows;
    if (f->first < 0) f->first = 0;
    for (int i = 0; i < f->rows; i++) {
        const int row = f->first + i;
        wchar_t size[8];
        wsprintfW(size, L"%d", fonts ? 0 : kSizes[row]);
        Add(p, UI_ROW + row, LOOK_ROW, pad, pad + i * h, w - 2 * pad - S(p, 10), h, 0, fonts ? g_names[row].name : size)->on =
            fonts ? !lstrcmpiW(g_names[row].name, st.text.face) : kSizes[row] == st.text.size;
    }
    Finish(p, w, f->rows * h + 2 * pad);
}

void FlyoutBuild(Flyout* f, const UiState& st, const Settings& s, const MonitorFrame* frames, int count)
{
    Panel* p = &f->p;
    Begin(p);
    MenuRow rows[kMaxMonitors + 8];
    wchar_t text[2 * kMaxMonitors][24];
    int n = 0;
    if (f->kind == FLY_MODES || f->kind == FLY_MORE) {
        if (f->kind == FLY_MORE) {
            rows[n++] = { UI_UNDO, 0xE7A7, L"Undo", L"Ctrl+Z", false, !st.canUndo };
            rows[n++] = { UI_REDO, 0xE7A6, L"Redo", L"Ctrl+Y", false, !st.canRedo };
            rows[n++] = { UI_NONE, 0, L"", L"" };
        }
        rows[n++] = { UI_REGION, kRegion, L"Region", L"R", st.mode == MODE_REGION };
        rows[n++] = { UI_WINDOW, kWindow, L"Window", L"W", st.mode == MODE_WINDOW };
        if (count > 1) rows[n++] = { UI_NONE, 0, L"", L"" };
        n += Screens(rows + n, text, st, frames, count);
        Menu(p, rows, n);
    } else if (f->kind == FLY_SCREENS) {
        Menu(p, rows, Screens(rows, text, st, frames, count));
    } else if (f->kind == FLY_SAVE) {
        rows[n++] = { UI_SAVE, 0xE74E, L"Save", L"Ctrl+S" };
        rows[n++] = { UI_SAVE_AS, 0xE792, L"Save as", L"Ctrl+Shift+S" };
        Menu(p, rows, n);
    } else if (f->kind == FLY_INK) {
        const int pad = S(p, 12), cell = S(p, 32), w = S(p, 240);
        int x = pad - S(p, 4), y = pad - S(p, 4);
        for (int i = 0; i <= s.paletteCount; i++, x += cell) {
            wchar_t name[24], key[2] = { (wchar_t)(L'1' + i), 0 };
            if (i < s.paletteCount) wsprintfW(name, L"Color %d", i + 1);
            else lstrcpyW(name, L"Custom color");
            Add(p, UI_COLOR + i, LOOK_COLOR, x, y, cell, cell, 0, name, key)->on = i == st.colorIndex;
        }
        y += cell + S(p, 4);
        if (st.colorIndex == s.paletteCount) {
            Add(p, UI_SPECTRUM, LOOK_SPECTRUM, pad, y + S(p, 4), w, S(p, 128), 0, L"Saturation and brightness");
            Add(p, UI_HUE, LOOK_HUE, pad, y + S(p, 140), w, S(p, 20), 0, L"Hue");
            y += S(p, 168);
        }
        if (st.inkFor != TOOL_TEXT) {
            wchar_t value[12];
            wsprintfW(value, L"%d px", st.width);
            Add(p, UI_WIDTH, LOOK_SLIDER, pad, y, w, S(p, 56), 0, L"Thickness", value);
            y += S(p, 56);
        }
        Finish(p, w + 2 * pad, y + S(p, 8));
    } else if (f->kind == FLY_FONTS || f->kind == FLY_SIZES) {
        List(f, st);
    }
}

int ListFind(const Flyout* f, const wchar_t* prefix)
{
    const int len = lstrlenW(prefix);
    for (int i = 0; len && i < f->total; i++) {
        wchar_t label[LF_FACESIZE];
        if (f->kind == FLY_FONTS) lstrcpynW(label, g_names[i].name, LF_FACESIZE);
        else wsprintfW(label, L"%d", kSizes[i]);
        if (lstrlenW(label) >= len && CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, label, len, prefix, len) == CSTR_EQUAL)
            return i;
    }
    return -1;
}

void ListReveal(Flyout* f, int row)
{
    if (row < f->first) f->first = row;
    if (row >= f->first + f->rows) f->first = row - f->rows + 1;
}

RECT ListThumb(const Flyout* f)
{
    RECT r = {};
    const Panel* p = &f->p;
    if ((f->kind != FLY_FONTS && f->kind != FLY_SIZES) || f->total <= f->rows) return r;
    const int top = p->box.top + S(p, 8), track = p->box.bottom - S(p, 8) - top;
    int h = track * f->rows / f->total;
    if (h < S(p, 32)) h = S(p, 32);
    const int y = top + (track - h) * f->first / (f->total - f->rows);
    SetRect(&r, p->box.right - S(p, 10), y, p->box.right - S(p, 4), y + h);
    return r;
}

void TipBuild(Panel* p, const Item& it)
{
    p->count = 0;
    ZeroMemory(p->items, sizeof(Item));
    Item& t = p->items[p->count++];
    lstrcpynW(t.text, ItemName(it), ARRAYSIZE(t.text));
    if (it.look != LOOK_SLIDER) lstrcpynW(t.keys, it.keys, ARRAYSIZE(t.keys));
    const int keys = t.keys[0] ? S(p, 12) + UiWidth(t.keys, 12, UI_TEXT, p->dpi) : 0;
    SetRect(&t.r, S(p, 10), 0, S(p, 10) + UiWidth(t.text, 12, UI_TEXT, p->dpi) + keys, S(p, 30));
    Finish(p, t.r.right + S(p, 10), S(p, 30));
}

void SizeBuild(Panel* p, int w, int h)
{
    p->count = 0;
    ZeroMemory(p->items, sizeof(Item));
    Item& t = p->items[p->count++];
    wsprintfW(t.text, L"%d \x00D7 %d", w, h);
    // Digits are all as wide as 0, so the label keeps its width while the numbers run.
    SetRect(&t.r, 0, 0, UiWidth(t.text, 12, UI_TEXT, p->dpi) + S(p, 16), S(p, 24));
    Finish(p, t.r.right, t.r.bottom);
}

// ---- drawing ----

static void Round(Canvas* c, const RECT& r, float radius)
{
    CanvasRoundRect(c, (float)r.left, (float)r.top, (float)r.right, (float)r.bottom, radius);
}

static void Ring(Canvas* c, const RECT& r, float radius, int width)
{
    CanvasRoundRectStroke(c, (float)r.left, (float)r.top, (float)r.right, (float)r.bottom, radius, (float)width);
}

static RECT Inset(const RECT& r, int x, int y)
{
    return RECT{ r.left + x, r.top + y, r.right - x, r.bottom - y };
}

// The ink of an item's icon and text for its state.
static unsigned Ink(const Item& it)
{
    const LiteColors& k = g_look.c;
    if (it.off) return k.textDisabled;
    if (g_look.highContrast && (it.hot > .5f || it.on)) return 0xFF000000 | g_look.onAccent;
    return it.down > .5f ? k.text2 : k.text;
}

// The tile behind an item: hover and pressed fade in, a chosen one keeps the hover fill.
static void Tile(Canvas* c, const Item& it, const RECT& r, float radius)
{
    const LiteColors& k = g_look.c;
    if (g_look.highContrast) {
        const float a = it.on || it.hot > .5f ? 1.f : 0.f;
        if (a > 0 && !it.off) {
            Round(c, r, radius);
            CanvasFill(c, g_look.accent);
        }
        return;
    }
    const float hover = (float)(k.hover >> 24), pressed = (float)(k.pressed >> 24);
    float a = it.off ? 0 : hover * it.hot + (pressed - hover * it.hot) * it.down;
    if (it.on) a = hover + a * .5f;
    if (a < .5f) return;
    Round(c, r, radius);
    CanvasFill(c, k.hover & 0xFFFFFF, (int)(a + .5f));
}

static void Glyph(const Panel* p, Canvas* c, const RECT& r, wchar_t glyph, float size, unsigned argb)
{
    const wchar_t s[2] = { glyph, 0 };
    UiText(c, s, r, size, UI_ICON, p->dpi, argb, UI_CENTER);
}

static bool Lite(const Settings& s) { return s.style == STYLE_LITE; }

// The accent mark for the chosen item, centered on x: a 4 px dot in Lite style, or a 16x3 px pill in Windows 11.
static void Pill(const Panel* p, Canvas* c, float x, int bottom, bool lite)
{
    if (g_look.highContrast) return;   // the whole tile has the accent color there
    if (lite) {
        const float r = (float)S(p, 2);
        CanvasDisc(c, x, bottom - r, r);
        CanvasFill(c, g_look.accent);
        return;
    }
    const float w = (float)S(p, 16), h = (float)S(p, 3);
    CanvasRoundRect(c, x - w / 2, bottom - h, x + w / 2, (float)bottom, h / 2);
    CanvasFill(c, g_look.accent);
}

// A control's frame: clean rounded pill in Lite style, or WinUI's framed box with stronger edge in Windows 11.
static void Control(const Panel* p, Canvas* c, const Item& it, const RECT& r, bool lite)
{
    const LiteColors& k = g_look.c;
    const float rad = (float)S(p, lite ? 8 : 4);
    const int line = S(p, 1);
    Round(c, r, rad);
    FillArgb(c, it.down > .5f ? k.controlPressed : it.hot > .5f ? k.controlHover : lite ? k.layer : k.control);
    Ring(c, r, rad, line);
    FillArgb(c, k.controlStroke);
    if (lite) return;
    const int y = g_look.light ? r.bottom - line : r.top;
    CanvasRoundRect(c, r.left + rad, (float)y, r.right - rad, (float)(y + line), 0);
    FillArgb(c, k.controlEdge, .6f);
}

static void DrawInk(const Panel* p, Canvas* c, const Item& it, const UiState& st)
{
    const float cy = (it.r.top + it.r.bottom) * .5f, x = (float)it.r.left + S(p, 20), len = (float)S(p, 12);
    if (st.inkFor == TOOL_TEXT) {
        CanvasDisc(c, x, cy, S(p, 16) * .5f);
        FillArgb(c, g_look.c.controlStrong);
        CanvasDisc(c, x, cy, S(p, 16) * .5f - S(p, 1));
        CanvasFill(c, st.color);
        return;
    }
    float half = st.width * p->dpi / 96.f * .5f;
    const float most = S(p, 20) * .5f;
    half = half > most ? most : half;
    const float reach = len - half > 0 ? len - half : 0;
    // A color close to the panel's own gets an outline.
    if (LiteContrast(st.color, g_look.c.flyout.solid) < 2.f) {
        CanvasSegment(c, x - reach, cy, x + reach, cy, half + S(p, 1));
        FillArgb(c, g_look.c.controlStrong);
    }
    CanvasSegment(c, x - reach, cy, x + reach, cy, half);
    CanvasFill(c, st.color);
}

// Fills the coverage on c with a color per pixel of r, caching the generated bitmap across hover/slider paints.
template <class F> static void ShadeCached(ShadeCache& cache, float key, Canvas* c, const RECT& r, F rgb)
{
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (!cache.px || cache.w != w || cache.h != h || cache.key != key) {
        if (!cache.px || cache.w * cache.h < w * h) {
            if (cache.px) HeapFree(GetProcessHeap(), 0, cache.px);
            cache.px = (DWORD*)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)w * h * sizeof(DWORD));
        }
        if (!cache.px) {
            cache.w = cache.h = 0;
            CanvasFill(c, 0x808080);
            return;
        }
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) cache.px[(SIZE_T)y * w + x] = rgb(x, y);
        cache.w = w;
        cache.h = h;
        cache.key = key;
    }
    CanvasFillImage(c, cache.px, r);
}

static void DrawSpectrum(const Panel* p, Canvas* c, const Item& it, const Flyout& f, DWORD custom)
{
    const RECT& r = it.r;
    const float w = (float)(r.right - r.left - 1), h = (float)(r.bottom - r.top - 1);
    const DWORD pure = HsvToRgb(f.hue, 1, 1);
    const float hr = (float)((pure >> 16) & 255), hg = (float)((pure >> 8) & 255), hb = (float)(pure & 255);
    Round(c, r, (float)S(p, 4));
    ShadeCached(g_specCache, f.hue, c, r, [&](int x, int y) {
        const float s = x / w, v = 1 - y / h;
        auto ch = [&](float k) { return (DWORD)(v * (255 + (k - 255) * s) + .5f); };
        return ch(hr) << 16 | ch(hg) << 8 | ch(hb);
    });
    const float x = r.left + .5f + f.sat * w, y = r.top + .5f + (1 - f.val) * h, d = (float)S(p, 8);
    CanvasDisc(c, x, y, d + S(p, 1));
    CanvasFill(c, 0x000000, 120);
    CanvasDisc(c, x, y, d);
    CanvasFill(c, 0xFFFFFF);
    CanvasDisc(c, x, y, d - S(p, 2));
    CanvasFill(c, custom);
}

// The round knob of WinUI's slider. dot: the color inside.
static void Knob(const Panel* p, Canvas* c, const Item& it, float x, float y, DWORD dot)
{
    const float out = S(p, 20) * .5f, in = S(p, 12) * .5f + S(p, 1) * it.hot - S(p, 2) * it.down;
    CanvasDisc(c, x, y, out);
    FillArgb(c, g_look.c.controlEdge);
    CanvasDisc(c, x, y, out - S(p, 1));
    CanvasFill(c, g_look.light ? 0xFFFFFF : LiteMix(g_look.c.flyout.solid, 0xFFFFFF, .12f));
    CanvasDisc(c, x, y, in);
    CanvasFill(c, dot);
}

float Unit(float v, float lo, float hi)
{
    v = (v - lo) / (hi - lo);
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static void DrawSlider(const Panel* p, Canvas* c, const Item& it, const UiState& st, const Flyout& f)
{
    const LiteColors& k = g_look.c;
    const RECT& r = it.r;
    const float knob = S(p, 20) * .5f, x0 = r.left + knob, x1 = r.right - knob;
    if (it.look == LOOK_HUE) {
        const float cy = (r.top + r.bottom) * .5f, half = S(p, 12) * .5f;
        const RECT bar = { r.left, (LONG)(cy - half), r.right, (LONG)(cy + half) };
        Round(c, bar, half);
        ShadeCached(g_hueCache, (float)p->dpi, c, bar, [&](int x, int) { return HsvToRgb(359.9f * Unit(r.left + x + .5f, x0, x1), 1, 1); });
        Knob(p, c, it, x0 + (x1 - x0) * f.hue / 360.f, cy, HsvToRgb(f.hue, 1, 1));
        return;
    }
    RECT label = { r.left, r.top, r.right, r.top + S(p, 24) };
    UiText(c, it.name, label, 12, UI_TEXT, p->dpi, k.text2, UI_LEFT);
    UiText(c, it.keys, label, 12, UI_TEXT, p->dpi, k.text2, UI_RIGHT);
    const float cy = (float)r.top + S(p, 40), half = S(p, 4) * .5f, x = x0 + (x1 - x0) * SliderPos(st.width);
    CanvasRoundRect(c, (float)r.left, cy - half, (float)r.right, cy + half, half);
    FillArgb(c, k.controlStrong);
    CanvasRoundRect(c, (float)r.left, cy - half, x, cy + half, half);
    CanvasFill(c, g_look.accent);
    Knob(p, c, it, x, cy, g_look.accent);
}

static void DrawColor(const Panel* p, Canvas* c, const Item& it, const UiState& st, const Settings& s)
{
    const float cx = (it.r.left + it.r.right) * .5f, cy = (it.r.top + it.r.bottom) * .5f, rad = S(p, 24) * .5f;
    const int i = it.id - UI_COLOR;
    const float shrink = it.on ? (float)S(p, 4) : it.down * S(p, 2);
    if (it.on) {   // a ring around the color, with a gap
        CanvasDisc(c, cx, cy, rad + S(p, 1));
        CanvasFill(c, g_look.accent);
        CanvasDisc(c, cx, cy, rad - S(p, 1));
        CanvasFill(c, g_look.c.flyout.solid);
    }
    const float in = rad - shrink;
    if (i == s.paletteCount) {   // the custom color sits in a ring of all hues
        const RECT box = { (LONG)(cx - rad), (LONG)(cy - rad), (LONG)(cx + rad), (LONG)(cy + rad) };
        CanvasDisc(c, cx, cy, in);
        ShadeCached(g_wheelCache, (float)p->dpi, c, box, [&](int x, int y) {
            return HsvToRgb(atan2f(box.top + y + .5f - cy, box.left + x + .5f - cx) * 57.29578f + 180.f, .85f, 1);
        });
        CanvasDisc(c, cx, cy, in * .55f);
        CanvasFill(c, st.custom);
        return;
    }
    CanvasDisc(c, cx, cy, in);
    FillArgb(c, g_look.c.controlStrong, .6f);
    CanvasDisc(c, cx, cy, in - S(p, 1));
    CanvasFill(c, s.palette[i]);
    if (it.hot > 0 && !it.on) {
        CanvasDisc(c, cx, cy, in - S(p, 1));
        CanvasFill(c, 0xFFFFFF, (int)(38 * it.hot));
    }
}

static void DrawItem(const Panel* p, Canvas* c, const Item& it, const UiState& st, const Settings& s, const Flyout* f)
{
    const LiteColors& k = g_look.c;
    const bool lite = Lite(s);
    const float rad = (float)S(p, lite ? (f ? 8 : 10) : 4);
    const int two = S(p, 2);
    RECT r = it.r;
    unsigned ink = Ink(it);
    switch (it.look) {
    case LOOK_LINE:
        if (r.right - r.left > r.bottom - r.top) {   // between menu rows
            const int y = (r.top + r.bottom) / 2;
            CanvasRoundRect(c, (float)p->box.left + S(p, lite ? 10 : 1), (float)y, (float)p->box.right - S(p, lite ? 10 : 1), (float)y + S(p, 1), 0);
        } else {
            const int x = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, half = S(p, lite ? 9 : 12);
            CanvasRoundRect(c, (float)x, (float)cy - half, (float)x + S(p, 1), (float)cy + half, 0);
        }
        FillArgb(c, k.divider);
        break;
    case LOOK_BUTTON:
        Tile(c, it, Inset(r, two, two), rad);
        if (it.on && p->items[0].id != UI_REGION) Pill(p, c, (r.left + r.right) * .5f, r.bottom - S(p, 4), lite);
        if (it.opens && r.right - r.left > r.bottom - r.top) {
            RECT a = { r.right - S(p, 22), r.top + S(p, 1), r.right - S(p, 6), r.bottom + S(p, 1) };
            Glyph(p, c, a, kDown, 8, it.off ? ink : k.text2);
            r.right -= S(p, 12);
        }
        Glyph(p, c, r, it.glyph, 16, ink);
        break;
    case LOOK_LABEL: {
        Tile(c, it, Inset(r, two, two), rad);
        RECT g = { r.left + S(p, 12), r.top, r.left + S(p, 28), r.bottom }, t = { r.left + S(p, 36), r.top, r.right, r.bottom };
        Glyph(p, c, g, it.glyph, 16, ink);
        UiText(c, it.text, t, 14, UI_TEXT, p->dpi, ink, UI_LEFT);
        break;
    }
    case LOOK_CHEVRON: {
        Tile(c, it, Inset(r, two, two), rad);
        OffsetRect(&r, 0, S(p, 1));
        Glyph(p, c, r, it.glyph, 8, ink);
        break;
    }
    case LOOK_ACCENT: {
        const RECT b = Inset(r, 0, S(p, 4));
        Round(c, b, lite ? (b.bottom - b.top) * .5f : rad);
        CanvasFill(c, g_look.accent, (int)(255 * (1 - .1f * it.hot - .1f * it.down)));
        ink = 0xFF000000 | g_look.onAccent;
        RECT g = { r.left + S(p, 12), r.top, r.left + S(p, 28), r.bottom };
        if (!it.text[0]) g = r;
        Glyph(p, c, g, it.glyph, 16, ink);
        RECT t = { r.left + S(p, 34), r.top, r.right, r.bottom };
        UiText(c, it.text, t, 14, UI_TEXT, p->dpi, ink, UI_LEFT);
        break;
    }
    case LOOK_COMBO: {
        const RECT b = Inset(r, 0, S(p, 4));
        Control(p, c, it, b, lite);
        RECT t = { r.left + S(p, 11), r.top, r.right - S(p, 28), r.bottom }, a = { r.right - S(p, 26), r.top, r.right - S(p, 6), r.bottom };
        UiText(c, it.text, t, 14, UI_TEXT, p->dpi, ink, UI_LEFT);
        Glyph(p, c, a, it.glyph, 10, g_look.highContrast ? ink : k.text2);
        break;
    }
    case LOOK_INK: {
        Tile(c, it, Inset(r, two, two), rad);
        DrawInk(p, c, it, st);
        RECT a = { r.right - S(p, 22), r.top + S(p, 1), r.right - S(p, 6), r.bottom + S(p, 1) };
        Glyph(p, c, a, it.glyph, 8, g_look.highContrast ? ink : k.text2);
        break;
    }
    case LOOK_CLOSE:
        if (g_look.highContrast) {
            Tile(c, it, Inset(r, two, two), rad);
        } else if (it.hot > 0) {   // red, as on every title bar
            Round(c, Inset(r, two, two), rad);
            CanvasFill(c, 0xC42B1C, (int)(255 * it.hot * (1 - .1f * it.down)));
            if (it.hot > .5f) ink = 0xFFFFFFFF;
        }
        Glyph(p, c, r, it.glyph, 12, ink);
        break;
    case LOOK_ROW: {
        const RECT b = Inset(r, 0, two);
        Tile(c, it, b, rad);
        const bool list = it.id >= UI_ROW;
        if (it.on && !g_look.highContrast) {
            const float cy = (r.top + r.bottom) * .5f;
            if (lite) {
                CanvasDisc(c, (float)r.left + S(p, 5), cy, (float)S(p, 2));
                CanvasFill(c, g_look.accent);
            } else {
                const float half = S(p, 16) * .5f;
                CanvasRoundRect(c, (float)r.left, cy - half, (float)r.left + S(p, 3), cy + half, S(p, 3) * .5f);
                CanvasFill(c, g_look.accent);
            }
        }
        RECT t = { r.left + S(p, list ? 12 : 40), r.top, r.right - S(p, 12), r.bottom };
        if (it.glyph) {
            RECT g = { r.left + S(p, 12), r.top, r.left + S(p, 28), r.bottom };
            Glyph(p, c, g, it.glyph, 16, ink);
        }
        if (it.keys[0]) UiText(c, it.keys, t, 12, UI_TEXT, p->dpi, it.off || ink != k.text ? ink : k.text2, UI_RIGHT);
        const int row = it.id - UI_ROW;
        const bool own = list && f && f->kind == FLY_FONTS && row < g_nameCount && !g_names[row].symbol;
        UiText(c, it.text, t, 14, UI_TEXT, p->dpi, ink, UI_LEFT, own ? it.text : nullptr);
        break;
    }
    case LOOK_COLOR: DrawColor(p, c, it, st, s); break;
    case LOOK_SPECTRUM: DrawSpectrum(p, c, it, *f, st.custom); break;
    case LOOK_HUE:
    case LOOK_SLIDER: DrawSlider(p, c, it, st, *f); break;
    }
}

// Windows' focus rectangle: a 2 px line with a 1 px line inside.
static void FocusRing(const Panel* p, Canvas* c, const Item& it, bool lite)
{
    const bool slim = it.look == LOOK_ACCENT || it.look == LOOK_COMBO;
    RECT r = it.look == LOOK_ROW ? Inset(it.r, 0, S(p, 2)) : slim ? Inset(it.r, 0, S(p, 4)) : Inset(it.r, S(p, 2), S(p, 2));
    if (it.look == LOOK_COLOR || it.look == LOOK_SPECTRUM || it.look == LOOK_HUE) r = Inset(it.r, -S(p, 2), -S(p, 2));
    if (it.look == LOOK_SLIDER) r = RECT{ it.r.left - S(p, 4), it.r.top + S(p, 26), it.r.right + S(p, 4), it.r.bottom - S(p, 2) };
    const float outRad = lite && it.look == LOOK_ACCENT ? (r.bottom - r.top) * .5f : (float)S(p, lite ? 10 : 5);
    const float inRad = outRad > S(p, 2) ? outRad - S(p, 2) : 0;
    Ring(c, Inset(r, S(p, 2), S(p, 2)), inRad, S(p, 1));
    FillArgb(c, g_look.c.focusInner);
    Ring(c, r, outRad, S(p, 2));
    FillArgb(c, g_look.c.focusOuter);
}

void PanelDraw(Panel* p, const UiState* st, const Settings& s, const Flyout* f, int focus, bool acrylic, const RECT& monitor,
               SceneFn scene)
{
    const bool lite = Lite(s);
    if (!p->stale && !p->stalePlate) return;
    if (p->stalePlate && !LayerPlate(&p->layer, p->box, monitor, p->dpi, acrylic && st, lite, scene)) return;
    p->stale = p->stalePlate = false;
    Canvas c;
    if (!LayerBegin(&p->layer, &c)) return;
    if (st) {
        for (int i = 0; i < p->count; i++) DrawItem(p, &c, p->items[i], *st, s, f);
        if (p->count && p->items[0].id == UI_REGION && p->items[0].look != LOOK_ROW)
            Pill(p, &c, p->box.left + p->pill, p->items[0].r.bottom - S(p, 4), lite);
        if (f) {
            const RECT t = ListThumb(f);
            if (!IsRectEmpty(&t)) {
                Round(&c, t, (t.right - t.left) * .5f);
                FillArgb(&c, g_look.c.controlStrong);
            }
        }
        const Item* it = focus ? PanelFind(p, focus) : nullptr;
        if (it) FocusRing(p, &c, *it, lite);
    } else {
        const Item& t = p->items[0];
        UiText(&c, t.text, t.r, 12, UI_TEXT, p->dpi, g_look.c.text, t.keys[0] ? UI_LEFT : UI_CENTER);
        UiText(&c, t.keys, t.r, 12, UI_TEXT, p->dpi, g_look.c.text2, UI_RIGHT);
    }
    const int radius = lite ? (!st ? 10 : f ? 14 : 16) : (st ? 8 : 4);
    LayerEnd(&p->layer, p->dpi, radius, st ? 16 : 8);
}

// ---- finding ----

const wchar_t* ItemName(const Item& it) { return it.name[0] ? it.name : it.text; }
bool ItemFocusable(const Item& it) { return it.id != UI_NONE && !it.off; }

const Item* PanelHit(const Panel* p, POINT at)
{
    for (int i = 0; p->up && i < p->count; i++)
        if (p->items[i].id && PtInRect(&p->items[i].r, at)) return &p->items[i];
    return nullptr;
}

const Item* PanelFind(const Panel* p, int id)
{
    for (int i = 0; i < p->count; i++)
        if (p->items[i].id == id) return &p->items[i];
    return nullptr;
}

// ---- placement ----

int BarMonitor(const RECT& sel, const MonitorFrame* frames, int count, POINT pointer)
{
    int best = 0;
    long long most = -1;
    for (int i = 0; i < count; i++) {
        RECT part;
        if (!IntersectRect(&part, &sel, &frames[i].rc)) continue;
        if (PtInRect(&frames[i].rc, pointer)) return i;
        const long long area = (long long)(part.right - part.left) * (part.bottom - part.top);
        if (area > most) {
            most = area;
            best = i;
        }
    }
    return best;
}

static int Clamp(int v, int lo, int hi) { return v > hi ? (hi > lo ? hi : lo) : v < lo ? lo : v; }

RECT BarBox(const RECT& sel, SIZE size, const RECT& monitor, UINT dpi, int position, int* side)
{
    const int gap = MulDiv(12, (int)dpi, 96), edge = MulDiv(8, (int)dpi, 96);
    RECT v;
    if (!IntersectRect(&v, &sel, &monitor)) v = monitor;
    const bool below = sel.bottom + gap + size.cy + edge <= monitor.bottom, above = sel.top - gap - size.cy - edge >= monitor.top;
    int y;
    if (below && (position != TOOLBAR_ABOVE || !above)) {
        *side = 1;
        y = sel.bottom + gap;
    } else if (above) {
        *side = -1;
        y = sel.top - gap - size.cy;
    } else {
        *side = 0;
        y = v.bottom - gap - size.cy;
    }
    const int x = Clamp((v.left + v.right - size.cx) / 2, monitor.left + edge, monitor.right - edge - size.cx);
    y = Clamp(y, monitor.top + edge, monitor.bottom - edge - size.cy);
    return RECT{ x, y, x + size.cx, y + size.cy };
}

RECT LabelBox(const RECT& sel, SIZE size, const RECT& monitor, UINT dpi, bool below)
{
    const int gap = MulDiv(8, (int)dpi, 96);
    RECT v;
    if (!IntersectRect(&v, &sel, &monitor)) v = monitor;
    int y = below ? sel.bottom + gap : sel.top - gap - size.cy;
    if (y < monitor.top || y + size.cy > monitor.bottom) y = below ? v.bottom - gap - size.cy : v.top + gap;   // inside
    const bool inside = y >= v.top && y < v.bottom;
    const int x = Clamp(v.left + (inside ? gap : 0), monitor.left, monitor.right - size.cx);
    y = Clamp(y, monitor.top, monitor.bottom - size.cy);
    return RECT{ x, y, x + size.cx, y + size.cy };
}

// The square makes the thin end finer.
int SliderWidth(float t)
{
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return kMinStrokeWidth + (int)((kMaxStrokeWidth - kMinStrokeWidth) * t * t + .5f);
}

float SliderPos(int width)
{
    if (width <= kMinStrokeWidth) return 0;
    if (width >= kMaxStrokeWidth) return 1;
    return sqrtf((float)(width - kMinStrokeWidth) / (kMaxStrokeWidth - kMinStrokeWidth));
}
