// Runs the overlay on made-up screens, with windows that never show: its input handlers, layout and painting are the
// real ones. Exit code = number of failures.
#include "app/overlay/overlay_state.h"
#include <stdio.h>

static int g_failures, g_checks;
static const char* g_case = "";

#define CHECK(cond) do { g_checks++; if (!(cond)) { g_failures++; \
    printf("FAIL %s:%d (%s): %s\n", __FILE__, __LINE__, g_case, #cond); } } while (0)

void NotifyUser(const wchar_t*, const wchar_t*, ...) {}

// ---- made-up screens ----

enum Picture { WHITE, BLACK, BUSY };
static MonitorFrame g_frames[4];
static int g_frameCount;
static WindowItem g_windows[3];
static Settings g_settings;
static Image g_shot[4];          // what the invalidated areas made of each monitor
static HRGN g_invalid[4];

static HDC g_dc;

static HGDIOBJ Into(const Image& img) { return SelectObject(g_dc, img.dib); }

static bool MakeImage(Image* img, int w, int h)
{
    BITMAPINFO bi = {};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    void* bits = nullptr;
    img->dib = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    img->px = (DWORD*)bits;
    img->w = w;
    img->h = h;
    return img->dib != nullptr;
}

static void Fill(const RECT& r, COLORREF c)
{
    HBRUSH b = CreateSolidBrush(c);
    FillRect(g_dc, &r, b);
    DeleteObject(b);
}

// A desktop with a colorful wallpaper and two windows full of text.
static void DrawBusy(const Image& img)
{
    for (int y = 0; y < img.h; y++)
        for (int x = 0; x < img.w; x++) {
            const float u = (float)x / img.w, v = (float)y / img.h;
            img.px[(SIZE_T)y * img.w + x] = HsvToRgb(fmodf(200 + 160 * u + 60 * sinf(v * 5), 360), .75f, .35f + .6f * fabsf(sinf(u * 9 + v * 7)));
        }
    HGDIOBJ old = Into(img);
    HFONT font = CreateFontW(-18, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(g_dc, font);
    SetBkMode(g_dc, TRANSPARENT);
    for (int k = 0; k < 2; k++) {
        const RECT win = { img.w * (1 + 5 * k) / 11, img.h * (2 + 2 * k) / 12, img.w * (5 + 5 * k) / 11, img.h * (8 + 2 * k) / 12 };
        Fill(win, k ? RGB(32, 32, 32) : RGB(255, 255, 255));
        Fill(RECT{ win.left, win.top, win.right, win.top + 40 }, k ? RGB(45, 45, 45) : RGB(243, 243, 243));
        SetTextColor(g_dc, k ? RGB(220, 220, 220) : RGB(20, 20, 20));
        for (int y = win.top + 60; y < win.bottom - 30; y += 26)
            ExtTextOutW(g_dc, win.left + 20, y, ETO_CLIPPED, &win, L"The quick brown fox jumps over the lazy dog, 0123456789 times a day.", 68, nullptr);
    }
    SelectObject(g_dc, oldFont);
    DeleteObject(font);
    SelectObject(g_dc, old);
    GdiFlush();
}

static void AddMonitor(int x, int y, int w, int h, UINT dpi, Picture pic)
{
    MonitorFrame& f = g_frames[g_frameCount];
    f = {};
    f.rc = RECT{ x, y, x + w, y + h };
    f.dpi = dpi;
    f.primary = !g_frameCount;
    MakeImage(&f.img, w, h);
    MakeImage(&g_shot[g_frameCount], w, h);
    if (pic == BUSY) DrawBusy(f.img);
    else for (int i = 0; i < w * h; i++) f.img.px[i] = pic == WHITE ? 0xFFFFFF : 0;
    g_invalid[g_frameCount] = CreateRectRgn(0, 0, w, h);
    g_frameCount++;
}

static void FreeScreens()
{
    OverlayDestroy();
    for (int i = 0; i < g_frameCount; i++) {
        DeleteObject(g_frames[i].img.dib);
        DeleteObject(g_shot[i].dib);
        DeleteObject(g_invalid[i]);
    }
    g_frameCount = 0;
}

static int WindowIndex(HWND hwnd)
{
    for (int i = 0; i < g.count; i++)
        if (g.win[i].hwnd == hwnd) return i;
    return -1;
}

BOOL NoteRgn(HWND hwnd, HRGN rgn, BOOL)
{
    const int i = WindowIndex(hwnd);
    if (i >= 0) CombineRgn(g_invalid[i], g_invalid[i], rgn, RGN_OR);
    return TRUE;
}

BOOL NoteRect(HWND hwnd, const RECT* r, BOOL)
{
    HRGN t = CreateRectRgnIndirect(r);
    NoteRgn(hwnd, t, FALSE);
    DeleteObject(t);
    return TRUE;
}

// ---- looks ----

enum LookKind { DARK, LIGHT, OLED, CONTRAST };

static void SetLook(LookKind k)
{
    LiteLook& l = g_look;
    l.light = k == LIGHT;
    l.oled = k == OLED;
    l.highContrast = k == CONTRAST;
    l.transparency = k != CONTRAST;
    l.animations = true;
    l.c = k == LIGHT ? kLiteLight : k == OLED ? kLiteOled : kLiteDark;
    l.accent = l.accentText = k == LIGHT ? 0x005FB8 : 0x60CDFF;
    l.onAccent = k == LIGHT ? 0xFFFFFF : 0x000000;
    if (k != CONTRAST) return;
    LiteColors& c = l.c;   // as LiteLookLoad does it, with Windows' "Night sky" colors
    const unsigned text = 0xFFFFFFFF, back = 0x000000;
    l.accent = 0xD6B4FD;
    l.onAccent = 0x2B2B2B;
    c.text = c.text2 = c.text3 = c.controlStrong = c.controlStroke = c.controlEdge = c.cardStroke = c.divider = text;
    c.panelStroke = c.flyoutStroke = c.focusOuter = c.critical = c.caution = c.success = text;
    c.textDisabled = 0xFFA6A6A6;
    c.hover = c.pressed = c.controlHover = c.controlPressed = 0xFF000000 | l.accent;
    c.control = c.field = c.card = c.layer = c.focusInner = 0xFF000000 | back;
    c.panel = c.flyout = { back, 1.f, 1.f, back };
}

// ---- driving it ----

static void PaintInvalid()
{
    for (int i = 0; i < g.count; i++) {
        PaintPanels(i);
        BYTE data[sizeof(RGNDATAHEADER) + 512 * sizeof(RECT)];
        RGNDATA* rd = (RGNDATA*)data;
        if (!GetRegionData(g_invalid[i], sizeof(data), rd)) continue;
        HGDIOBJ old = Into(g_shot[i]);
        for (DWORD k = 0; k < rd->rdh.nCount; k++) {
            RECT r = ((RECT*)rd->Buffer)[k];
            OffsetRect(&r, g.frames[i].rc.left, g.frames[i].rc.top);
            if (IntersectRect(&r, &r, &g.frames[i].rc)) PaintRect(&g.win[i], g_dc, r);
        }
        SelectObject(g_dc, old);
        SetRectRgn(g_invalid[i], 0, 0, 0, 0);
    }
    GdiFlush();
}

static void Run(int ms)
{
    for (int i = 0; i < ms; i += 8) {
        g.now += 8;
        Tick(8);
        PaintInvalid();
    }
}

// The picture made of invalidated areas only is the one a full repaint gives.
static bool SameAsFull()
{
    bool same = true;
    for (int i = 0; i < g.count; i++) {
        Image full;
        MakeImage(&full, g_shot[i].w, g_shot[i].h);
        HGDIOBJ old = Into(full);
        PaintRect(&g.win[i], g_dc, g.frames[i].rc);
        SelectObject(g_dc, old);
        GdiFlush();
        RECT bad = {};
        for (int k = 0; k < full.w * full.h; k++)
            if ((full.px[k] ^ g_shot[i].px[k]) & 0xFFFFFF) {
                const RECT px = { k % full.w, k / full.w, k % full.w + 1, k / full.w + 1 };
                UnionRect(&bad, &bad, &px);
            }
        if (!IsRectEmpty(&bad)) {
            printf("  stale on monitor %d: %d,%d to %d,%d; selection %d,%d to %d,%d\n", i + 1, bad.left, bad.top, bad.right,
                   bad.bottom, g.sel.left, g.sel.top, g.sel.right, g.sel.bottom);
            same = false;
        }
        DeleteObject(full.dib);
    }
    return same;
}

static void Begin(LookKind look, int mode = MODE_REGION)
{
    OverlayInput in = {};
    in.frames = g_frames;
    in.count = g_frameCount;
    in.windows = g_windows;
    in.windowCount = ARRAYSIZE(g_windows);
    in.settings = &g_settings;
    in.startMode = mode;
    in.customColor = 0x8E5BFF;
    in.textStyle.size = 24;
    CHECK(Setup(&in));
    SetLook(look);
    for (int i = 0; i < g.count; i++) {
        MakeWindow(i);
        g.win[i].shown = true;
        g.win[i].fade = 1;
    }
    g.cursor = POINT{ (g_frames[0].rc.left + g_frames[0].rc.right) / 2, (g_frames[0].rc.top + g_frames[0].rc.bottom) / 2 };
    g.ready = true;
    Run(400);
}

static void Move(int x, int y, int ms = 8)
{
    OnMouseMove(POINT{ x, y });
    Run(ms);
}

static void Drag(int x0, int y0, int x1, int y1)
{
    Move(x0, y0);
    OnMouseDown(POINT{ x0, y0 }, false);
    Run(8);
    for (int i = 1; i <= 8; i++) Move(x0 + (x1 - x0) * i / 8, y0 + (y1 - y0) * i / 8);
    OnMouseUp(POINT{ x1, y1 });
    Run(8);
}

static void Click(int x, int y)
{
    Move(x, y);
    OnMouseDown(POINT{ x, y }, false);
    Run(8);
    OnMouseUp(POINT{ x, y });
    Run(8);
}

static bool ClickItem(int on, int id)
{
    const Item* it = PanelFind(PanelOf(on), id);
    if (!it || !PanelOf(on)->up) return false;
    Click((it->r.left + it->r.right) / 2, (it->r.top + it->r.bottom) / 2);
    return true;
}

static void Key(WPARAM vk, bool ctrl = false, bool shift = false)
{
    BYTE keys[256] = {};
    if (ctrl) keys[VK_CONTROL] = 0x80;
    if (shift) keys[VK_SHIFT] = 0x80;
    SetKeyboardState(keys);
    g.ateKey = false;
    OnKey(g.win[0].hwnd, vk);
    if (!g.ateKey) {   // as TranslateMessage would
        if (vk == VK_RETURN) OnChar(L'\r');
        else if (vk == VK_SPACE) OnChar(L' ');
    }
    ZeroMemory(keys, sizeof(keys));
    SetKeyboardState(keys);
    if (!g.done) Run(8);
}

static void Type(const wchar_t* t)
{
    for (; *t; t++) OnChar(*t);
    Run(8);
}

static bool Inside(const RECT& in, const RECT& out)
{
    RECT u;
    UnionRect(&u, &in, &out);
    return EqualRect(&u, &out) != FALSE;
}

static int ToolButton(int tool) { return UI_TOOL + tool; }

static bool Selected(int l, int t, int r, int b)
{
    const RECT want = { l, t, r, b };
    return g.hasSel && EqualRect(&g.sel, &want);
}

static void OwnersMonitors(Picture pic)
{
    AddMonitor(0, 0, 1920, 1080, 96, pic);
    AddMonitor(-2560, 0, 2560, 1440, 120, pic);
    AddMonitor(1920, -371, 1080, 1920, 96, pic);
    g_windows[0].rc = RECT{ 200, 200, 900, 700 };
    g_windows[1].rc = RECT{ 600, 100, 1600, 900 };
    g_windows[2].rc = RECT{ -2560, 0, 0, 1392 };
}

// ---- checks ----

static void TestSelection()
{
    g_case = "selection";
    OwnersMonitors(BUSY);
    Begin(DARK);
    CHECK(g.capture.up && g.capture.monitor == 0);
    CHECK(g.capture.box.top == 16);
    CHECK(SameAsFull());

    Move(-1000, 500, 300);   // the capture bar follows the pointer to another monitor
    CHECK(g.capture.up && g.capture.monitor == 1);
    CHECK(Inside(g.capture.box, g_frames[1].rc));
    CHECK(SameAsFull());

    Drag(400, 300, 900, 600);
    CHECK(Selected(400, 300, 901, 601));
    Run(300);
    CHECK(!g.capture.up && g.capture.alpha == 0);
    CHECK(g.bar.up && g.bar.monitor == 0 && g.bar.box.top == 601 + 12);
    CHECK(g.label.up && g.label.box.bottom <= 300);
    CHECK(SameAsFull());

    // The tools stay where they are when the options change.
    const int x = PanelFind(&g.bar, ToolButton(TOOL_ARROW))->r.left;
    Key('T');
    CHECK(PanelFind(&g.bar, UI_FONT) && PanelFind(&g.bar, ToolButton(TOOL_ARROW))->r.left == x);
    Key('V');
    CHECK(!PanelFind(&g.bar, UI_INK) && PanelFind(&g.bar, ToolButton(TOOL_ARROW))->r.left == x);

    // Past the screen's edge a handle stops at it.
    Drag(400 - 8, 450, -2560, 450);
    CHECK(g.sel.left == -2560 && g.sel.right == 901);
    Drag(-1000, 601 + 8, -1000, 1439);
    CHECK(g.sel.bottom <= 1549);
    CHECK(Inside(g.sel, g.bounds));

    // The Select tool moves the selection at an empty spot, and it stops at the edge.
    Key(VK_DELETE);
    CHECK(!g.hasSel);
    Drag(400, 300, 900, 600);
    Drag(500, 400, 600, 450);
    CHECK(Selected(500, 350, 1001, 651));
    Key(VK_LEFT, true);
    Key(VK_DOWN, false, true);
    CHECK(Selected(490, 350, 991, 652));
    CHECK(SameAsFull());

    OnRightClick(POINT{ g.bar.box.left + 3, g.bar.box.top + 3 });   // on the bar it does nothing
    CHECK(g.hasSel);
    FreeScreens();
}

static void TestBarPlaces()
{
    g_case = "bar places";
    OwnersMonitors(WHITE);
    Begin(DARK);
    const RECT sels[] = { g.bounds, g_frames[0].rc, g_frames[1].rc, g_frames[2].rc, { 0, 0, 40, 1080 }, { 1900, 1060, 1930, 1090 },
                          { -10, 500, 10, 520 }, { 1920, 1500, 3000, 1549 }, { 1920, -371, 1925, -366 }, { -2560, 1430, -2550, 1440 } };
    for (const RECT& s : sels)
        for (const MonitorFrame& at : { g_frames[0], g_frames[1], g_frames[2] }) {
            g.cursor = POINT{ (at.rc.left + at.rc.right) / 2, (at.rc.top + at.rc.bottom) / 2 };
            for (const int tool : { TOOL_SELECT, TOOL_PEN, TOOL_TEXT }) {
                g.tool = tool;
                g.hasSel = false;
                Run(8);
                SelectRect(s);
                Run(8);
                RECT t;
                CHECK(g.bar.up && Inside(g.bar.box, g_frames[g.bar.monitor].rc));
                CHECK(IntersectRect(&t, &s, &at.rc) ? g.bar.monitor == MonitorIndexAt(g.cursor) : true);
                CHECK(!g.side || !IntersectRect(&t, &s, &g.bar.box));
                CHECK(Inside(g.label.box, g_frames[g.label.monitor].rc));
                for (const int opener : { UI_MODE_MENU, UI_INK, UI_FONT, UI_FONT_SIZE, UI_SAVE_MENU }) {
                    if (!PanelFind(&g.bar, opener)) continue;
                    Press(opener);
                    Run(8);
                    CHECK(g.fly.p.up && g.fly.p.count > 0 && Inside(g.fly.p.box, g_frames[g.bar.monitor].rc));
                    CHECK(!IntersectRect(&t, &g.fly.p.box, &g.bar.box));
                    CloseFlyout();
                }
            }
        }
    CHECK(SameAsFull());
    FreeScreens();

    // A low monitor: the lists get shorter instead of covering the bar.
    AddMonitor(0, 0, 1100, 640, 96, WHITE);
    Begin(DARK);
    Key('T');
    for (int bottom = 40; bottom < 640; bottom += 40) {
        g.hasSel = false;
        Run(8);
        SelectRect(RECT{ 100, 10, 900, bottom });
        Run(8);
        for (const int opener : { UI_FONT, UI_FONT_SIZE, UI_INK }) {
            Press(opener);
            Run(8);
            RECT t;
            CHECK(g.fly.p.up && !IntersectRect(&t, &g.fly.p.box, &g.bar.box) && Inside(g.fly.p.box, g_frames[0].rc));
            CHECK(opener == UI_INK || g.fly.rows >= 6);
            CloseFlyout();
        }
    }
    FreeScreens();

    // Narrow monitors: the bar gives up labels and moves things into its menu.
    for (const int w : { 1280, 1024, 800 }) {
        AddMonitor(0, 0, w, 768, 144, WHITE);
        Begin(DARK);
        CHECK(Inside(g.capture.box, g_frames[0].rc));
        g.tool = TOOL_TEXT;
        SelectRect(RECT{ 100, 100, 300, 200 });
        Run(8);
        CHECK(Inside(g.bar.box, g_frames[0].rc));
        CHECK(PanelFind(&g.bar, UI_COPY) && PanelFind(&g.bar, UI_CLOSE));
        CHECK(PanelFind(&g.bar, UI_UNDO) || PanelFind(&g.bar, UI_MORE));
        FreeScreens();
    }
}

static void TestKeyboard()
{
    g_case = "keyboard";
    OwnersMonitors(BUSY);
    Begin(DARK);
    // Tab reaches everything on the capture bar, then comes around.
    int seen = 0, first = 0;
    for (int i = 0; i < 20 && !(first && g.focusId == first); i++) {
        if (i == 1) first = g.focusId;
        Key(VK_TAB);
        seen++;
    }
    CHECK(seen == 6 && first == UI_REGION);
    Run(100);
    CHECK(g.tip.up);
    Key(VK_TAB);
    CHECK(g.focusId == UI_WINDOW);
    Key(VK_RETURN);
    CHECK(g.mode == MODE_WINDOW);
    Key(VK_RIGHT);
    Key(VK_RIGHT);
    CHECK(g.focusId == UI_FULL_MENU);
    Key(VK_SPACE);
    CHECK(g.fly.p.up && g.focusOn == ON_FLYOUT && g.focusId == UI_SCREEN);
    CHECK(SameAsFull());
    Key(VK_ESCAPE);
    CHECK(!g.fly.p.up && !g.done && g.focusId == UI_FULL_MENU);
    Key(VK_SPACE);
    Key(VK_DOWN);
    Key(VK_DOWN);
    Key(VK_RETURN);
    CHECK(Finished() && EqualRect(&g.sel, &g_frames[1].rc));
    CHECK(g.focusOn == ON_EDIT && g.focusId == UI_MODE_MENU);   // the focus went on into the edit bar

    // The window list without a mouse.
    Key('W');
    SetFocusItem(ON_NONE, UI_NONE);
    Key(VK_RIGHT);
    Key(VK_RIGHT);
    CHECK(g.pick >= 0);
    RECT r;
    CHECK(Highlight(&r));
    Key(VK_RETURN);
    CHECK(Finished() && EqualRect(&r, &g.sel));

    // The font list: letters jump, Enter picks.
    Key('T');
    Press(UI_FONT);
    Run(8);
    CHECK(ListOpen() && g.fly.total > 10);
    Type(L"cons");
    CHECK(g.focusId >= UI_ROW && !_wcsnicmp(FontAt(g.focusId - UI_ROW), L"cons", 4));
    CHECK(SameAsFull());
    Key(VK_RETURN);
    CHECK(!g.fly.p.up && !_wcsnicmp(g.text.face, L"cons", 4));

    // Sliders and the color field.
    Key('P');
    Press(UI_INK);
    Run(8);
    SetFocusItem(ON_FLYOUT, UI_WIDTH);
    const int w = g.widthPx;
    Key(VK_RIGHT);
    CHECK(g.widthPx == w + 1);
    Key((WPARAM)('1' + g_settings.paletteCount));
    CHECK(PanelFind(&g.fly.p, UI_SPECTRUM) != nullptr);
    SetFocusItem(ON_FLYOUT, UI_HUE);
    const DWORD c = g.customColor;
    Key(VK_RIGHT);
    CHECK(g.customColor != c);
    CHECK(SameAsFull());

    // Every item of every open bar has a name for screen readers, and the focus is where it says.
    HWND h = g.win[g.bar.monitor].hwnd;
    CHECK(AccessCount(h) > 10);
    for (long i = 1; i <= AccessCount(h); i++) {
        AccessItem a;
        CHECK(AccessGet(h, i, &a) && a.name[0] && a.role && !IsRectEmpty(&a.r));
    }
    AccessItem a;
    CHECK(AccessGet(h, AccessFocus(h), &a) && !lstrcmpW(a.name, L"Hue") && a.role == ROLE_SYSTEM_SLIDER);
    Key(VK_ESCAPE);
    CHECK(!g.done);
    Key(VK_ESCAPE);
    CHECK(g.done && g.action == OVERLAY_CANCEL);
    FreeScreens();
}

static void TestText()
{
    g_case = "text";
    Shape s = {};
    s.tool = TOOL_TEXT;
    s.fontPx = 24;
    ToolsInit(&g_settings);
    ShapeAddPoint(&s, POINT{ 100, 100 });
    TextEdit t;
    t.open(&s);
    for (const wchar_t* c = L"one two three"; *c; c++) t.insert(c, 1);
    CHECK(!lstrcmpW(s.text, L"one two three") && t.caret == 13);
    t.move(TEXT_WORD_LEFT, false);
    CHECK(t.caret == 8);
    t.move(TEXT_WORD_LEFT, true);
    CHECK(t.from() == 4 && t.to() == 8);
    t.insert(L"2 ", 2);
    CHECK(!lstrcmpW(s.text, L"one 2 three") && t.caret == 6);
    t.erase(-1, true);
    CHECK(!lstrcmpW(s.text, L"one three"));
    CHECK(t.undo(false) && !lstrcmpW(s.text, L"one 2 three"));
    CHECK(t.undo(false) && !lstrcmpW(s.text, L"one two three") && t.from() == 4 && t.to() == 8);
    CHECK(t.undo(false) && !lstrcmpW(s.text, L"one two"));
    CHECK(t.undo(false) && !lstrcmpW(s.text, L"one"));
    CHECK(t.undo(false) && s.len == 0 && !t.undo(false));
    while (t.undo(true)) {}
    CHECK(!lstrcmpW(s.text, L"one three"));
    t.move(TEXT_END, false);
    t.insert(L"\nab\xD83D\xDE00" L"cd", 7);
    CHECK(s.len == 16);
    t.move(TEXT_LEFT, false);
    t.move(TEXT_LEFT, false);
    t.move(TEXT_LEFT, false);
    CHECK(t.caret == 12);                    // over the whole emoji
    t.move(TEXT_UP, false);
    CHECK(t.caret > 0 && t.caret < 9);
    t.move(TEXT_DOWN, false);
    CHECK(t.caret >= 10);
    t.move(TEXT_HOME, false);
    CHECK(t.caret == 10);
    t.move(TEXT_BOTTOM, true);
    RECT lines[4];
    CHECK(t.selectionRects(lines, 4) == 1);
    t.select(0, s.len);
    CHECK(t.selectionRects(lines, 4) == 2 && lines[1].top > lines[0].top);
    for (int i = 0; i <= s.len; i++) {       // a click where the caret is goes there
        const RECT c = t.caretRect(i);
        const int at = t.hit(POINT{ c.left, (c.top + c.bottom) / 2 });
        CHECK(at == i || (i == 13 && at != 13));   // 13 lies inside the emoji
    }
    for (int i = 0; i < 300; i++) t.insert(i % 2 ? L" " : L"x", 1);   // more steps than are kept
    while (t.undo(false)) {}
    while (t.undo(true)) {}
    t.erase(1, false);
    t.close();
    ShapeFree(&s);

    OwnersMonitors(BUSY);
    Begin(DARK);
    Drag(400, 300, 900, 600);
    Key('T');
    Click(450, 400);
    CHECK(g.typed.text && g.typedIndex == -1);
    Type(L"Hello world");
    CHECK(SameAsFull());
    Key('A', true);
    Key('B', true);
    CHECK(g.typed.text->bold && g.typed.selected());
    CHECK(SameAsFull());
    Key(VK_RETURN);
    CHECK(!g.typed.text && g.doc.count == 1);
    Click(455, 402);                         // on the placed text: it opens again
    CHECK(g.typed.text && g.typedIndex == 0);
    Key(VK_END);
    Type(L"!");
    Click(800, 550);
    CHECK(!g.typed.text && g.doc.count == 1 && !lstrcmpW(g.doc.shapes[0].text, L"Hello world!"));
    Undo(false);
    CHECK(!lstrcmpW(g.doc.shapes[0].text, L"Hello world"));
    Undo(true);
    Click(455, 402);
    Type(L"xyz");
    Key(VK_ESCAPE);                          // Esc brings the text back as it was
    CHECK(!g.done && !lstrcmpW(g.doc.shapes[0].text, L"Hello world!"));
    Click(455, 402);
    Key('A', true);
    Key(VK_BACK);
    Key(VK_RETURN);
    CHECK(g.doc.count == 0);                 // emptied: gone, and undo brings it back
    Undo(false);
    CHECK(g.doc.count == 1 && !lstrcmpW(g.doc.shapes[0].text, L"Hello world!"));
    Run(8);
    CHECK(SameAsFull());

    // The Select tool scales a text at its corner; the opposite corner stays.
    Key('V');
    Click(455, 402);
    CHECK(g.picked == 0);
    const RECT was = g.doc.shapes[0].bounds;
    Drag(was.right - 1, was.bottom - 1, was.right + 120, was.bottom + 40);
    const RECT now = g.doc.shapes[0].bounds;
    CHECK(now.right > was.right && now.left == was.left && now.top == was.top);
    CHECK(SameAsFull());
    Key(VK_DELETE);
    CHECK(g.doc.count == 0 && g.hasSel);
    FreeScreens();
}

// The monitors change during a capture: a finished selection is copied, anything less is cancelled.
static void TestDisplayChange()
{
    g_case = "display change";
    for (const bool selected : { false, true }) {
        AddMonitor(0, 0, 1100, 640, 96, WHITE);   // not one of this PC's
        Begin(DARK);
        if (selected) SelectRect(RECT{ 100, 100, 500, 400 });
        OnDisplayChange();
        CHECK(g.done && g.action == (selected ? OVERLAY_CONFIRM : OVERLAY_CANCEL));
        FreeScreens();
    }
}

// A random session; the screen must never keep a stale pixel.
static void TestRepaint()
{
    g_case = "repaint";
    AddMonitor(0, 0, 1280, 720, 96, BUSY);
    AddMonitor(1280, -100, 900, 900, 144, BUSY);
    g_windows[0].rc = RECT{ 200, 200, 900, 700 };
    g_windows[1].rc = RECT{ 600, 100, 1600, 600 };
    g_windows[2].rc = RECT{ 0, 0, 1280, 680 };
    const int mode = g_settings.blurMode, style = g_settings.style;
    for (int look = DARK; look <= CONTRAST; look++) {
        g_settings.blurMode = look % 2 ? BLUR_GAUSSIAN : mode;
        g_settings.style = look % 2 ? STYLE_WIN11 : STYLE_LITE;
        Begin((LookKind)look, look % 3);
        unsigned seed = 12345u + look;
        auto rnd = [&](int n) { return (int)((seed = seed * 1664525u + 1013904223u) >> 8) % n; };
        for (int i = 0; i < 30 && !g.done; i++) {
            const int x = rnd(2180), y = rnd(900) - 100;
            const POINT p = { x < 1280 ? x : x, x < 1280 ? Limit(y, 0, 719) : Limit(y, -100, 799) };
            static const char kKeys[] = "VPBATUVPBATURWFUUUAAA123";
            const int what = rnd(12);
            switch (what) {
            case 0: case 1: case 2: {
                const RECT s = g.sel;
                if (g.hasSel && rnd(3)) Drag(s.left + rnd(s.right - s.left), s.top + rnd(s.bottom - s.top), p.x, p.y);
                else Drag(p.x, p.y, rnd(2180), rnd(700));
                break;
            }
            case 3: Move(p.x, p.y, rnd(200)); break;
            case 4: case 5: Key((WPARAM)kKeys[rnd(sizeof(kKeys) - 1)]); break;
            case 6: {
                const int on = 1 + rnd(3);
                const Panel* q = PanelOf(on);
                if (!q->up || !q->count) break;
                const int id = q->items[rnd(q->count)].id;
                if (id && id != UI_CLOSE && id != UI_COPY && id != UI_SAVE && id != UI_SAVE_AS) ClickItem(on, id);
                break;
            }
            case 7: Type(L"ab c"); break;
            case 8: Key(VK_TAB); break;
            case 9: Key((WPARAM)(rnd(2) ? 'Z' : 'Y'), true); break;
            case 10: OnWheel(rnd(2) ? 120 : -120); break;
            case 11: Key((WPARAM)(VK_LEFT + rnd(4)), rnd(2) != 0, rnd(2) != 0); break;
            }
            if (g.done) break;
            Run(8 + rnd(3) * 40);
            const bool same = SameAsFull();
            CHECK(same);
            if (!same) {
                printf("  look %d, step %d, action %d, tool %d, %d shapes\n", look, i, what, g.tool, g.doc.count);
                break;
            }
        }
        CHECK(!g.done);
        Run(2000);
        CHECK(!Tick(8));   // at rest nothing moves
        OverlayDestroy();
        for (int i = 0; i < g_frameCount; i++) SetRectRgn(g_invalid[i], 0, 0, g_shot[i].w, g_shot[i].h);
    }
    FreeScreens();
    g_settings.blurMode = mode;
    g_settings.style = style;
}

int main()
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_dc = CreateCompatibleDC(nullptr);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    SettingsDefaults(&g_settings);
    g_settings.barStyle = BAR_BLUR;
    TestSelection();
    TestBarPlaces();
    TestKeyboard();
    TestText();
    TestDisplayChange();
    TestRepaint();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures;
}
