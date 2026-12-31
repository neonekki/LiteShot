#include "app/overlay/overlay_state.h"
// ---- screen readers ----

long AccessCount(HWND hwnd)
{
    long n = 0;
    for (int on = ON_CAPTURE; on <= ON_FLYOUT; on++) {
        const Panel* p = PanelOf(on);
        for (int i = 0; p->up && !g.done && g.win[p->monitor].hwnd == hwnd && i < p->count; i++) n += p->items[i].id != 0;
    }
    return n;
}

static const Item* AccessItemAt(HWND hwnd, long child, int* on)
{
    for (*on = ON_CAPTURE; *on <= ON_FLYOUT; ++*on) {
        const Panel* p = PanelOf(*on);
        for (int i = 0; p->up && !g.done && g.win[p->monitor].hwnd == hwnd && i < p->count; i++)
            if (p->items[i].id && !--child) return &p->items[i];
    }
    return nullptr;
}

bool AccessGet(HWND hwnd, long child, AccessItem* out)
{
    int on;
    const Item* it = AccessItemAt(hwnd, child, &on);
    if (!it) return false;
    ZeroMemory(out, sizeof(*out));
    out->r = it->r;
    lstrcpynW(out->name, ItemName(*it), ARRAYSIZE(out->name));
    const bool slider = it->look == LOOK_SLIDER || it->look == LOOK_HUE || it->look == LOOK_SPECTRUM;
    const bool choice = (it->id >= UI_TOOL && it->id < UI_SCREEN) || it->id == UI_REGION || it->id == UI_WINDOW || it->id == UI_FULL;
    const bool toggle = it->id == UI_BOLD || it->id == UI_ITALIC || it->id == UI_UNDERLINE;
    out->role = slider ? ROLE_SYSTEM_SLIDER : it->id >= UI_ROW ? ROLE_SYSTEM_LISTITEM : it->look == LOOK_ROW ? ROLE_SYSTEM_MENUITEM
              : choice ? ROLE_SYSTEM_RADIOBUTTON : toggle ? ROLE_SYSTEM_CHECKBUTTON : it->look == LOOK_COMBO ? ROLE_SYSTEM_COMBOBOX
              : it->opens ? ROLE_SYSTEM_BUTTONMENU : ROLE_SYSTEM_PUSHBUTTON;
    if (it->look == LOOK_COMBO) lstrcpynW(out->value, it->text, ARRAYSIZE(out->value));
    else if (it->look == LOOK_SLIDER) lstrcpynW(out->value, it->keys, ARRAYSIZE(out->value));
    else if (it->look == LOOK_HUE) wsprintfW(out->value, L"%d", (int)g.fly.hue);
    else if (it->look == LOOK_SPECTRUM) wsprintfW(out->value, L"%d, %d", (int)(g.fly.sat * 100 + .5f), (int)(g.fly.val * 100 + .5f));
    else lstrcpynW(out->keys, it->keys, ARRAYSIZE(out->keys));
    out->state = STATE_SYSTEM_FOCUSABLE | (it->off ? STATE_SYSTEM_UNAVAILABLE : 0) | (it->opens ? STATE_SYSTEM_HASPOPUP : 0);
    if (it->on) out->state |= it->id >= UI_ROW ? STATE_SYSTEM_SELECTED : STATE_SYSTEM_CHECKED;
    return true;
}

long AccessFocus(HWND hwnd)
{
    int on;
    const Item* it;
    for (long c = 1; g.focusId && (it = AccessItemAt(hwnd, c, &on)) != nullptr; c++)
        if (on == g.focusOn && it->id == g.focusId) return c;
    return 0;
}

static const UINT WM_PRESS = WM_APP + 1;   // wParam: UI_*. A screen reader must not wait for a dialog to close

void AccessPress(HWND hwnd, long child)
{
    int on;
    const Item* it = AccessItemAt(hwnd, child, &on);
    if (it && !it->off) PostMessageW(hwnd, WM_PRESS, (WPARAM)it->id, 0);
}

// ---- windows ----

static OverlayWindow* FromHwnd(HWND hwnd)
{
    for (int i = 0; i < g.count; i++)
        if (g.win[i].hwnd == hwnd) return &g.win[i];
    return nullptr;
}

static BOOL CALLBACK SameMonitor(HMONITOR, HDC, LPRECT r, LPARAM left)
{
    for (int i = 0; i < g.count; i++)
        if (EqualRect(&g.frames[i].rc, r)) --*(int*)left;
    return TRUE;
}

// The pictures are safe, but the windows no longer fit: a finished selection is copied, not lost.
void OnDisplayChange()
{
    int left = g.count;
    EnumDisplayMonitors(nullptr, nullptr, SameMonitor, (LPARAM)&left);
    if (!left && GetSystemMetrics(SM_CMONITORS) == g.count) return;   // a new color format or refresh rate
    LogError(L"the monitors changed during the capture");
    if (g.exporting) return;
    if (Finished()) {
        Finish(OVERLAY_CONFIRM);
        return;
    }
    Finish(OVERLAY_CANCEL);
    NotifyUser(L"No screenshot", L"The monitors changed during the capture.");
}

static void PlaceInputMethod(HWND hwnd)
{
    typedef HIMC(WINAPI* GetFn)(HWND);
    typedef BOOL(WINAPI* SetFn)(HIMC, LPCOMPOSITIONFORM);
    typedef BOOL(WINAPI* ReleaseFn)(HWND, HIMC);
    HMODULE dll = GetModuleHandleW(L"imm32.dll");
    GetFn get = dll ? (GetFn)(void*)GetProcAddress(dll, "ImmGetContext") : nullptr;
    SetFn set = dll ? (SetFn)(void*)GetProcAddress(dll, "ImmSetCompositionWindow") : nullptr;
    ReleaseFn release = dll ? (ReleaseFn)(void*)GetProcAddress(dll, "ImmReleaseContext") : nullptr;
    HIMC ime = get && set && release && g.typed.text ? get(hwnd) : nullptr;
    if (!ime) return;
    const RECT k = g.typed.caretRect(g.typed.caret);
    COMPOSITIONFORM f = { CFS_POINT, { k.left, k.top }, {} };
    ScreenToClient(hwnd, &f.ptCurrentPos);
    set(ime, &f);
    release(hwnd, ime);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    OverlayWindow* w = FromHwnd(hwnd);
    if (g.done && msg != WM_PAINT) return DefWindowProcW(hwnd, msg, wp, lp);
    POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };   // for the mouse messages that have a client position
    if (w) {
        p.x += w->frame->rc.left;
        p.y += w->frame->rc.top;
    }
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (w) Paint(w);
        else ValidateRect(hwnd, nullptr);
        return 0;
    case WM_GETOBJECT:
        if (const LRESULT r = w ? AccessObject(hwnd, wp, lp) : 0) return r;
        break;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && !g.exporting) {
            POINT at;
            if (GetCursorPos(&at)) SetCursor(CursorFor(at));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
        SetCapture(hwnd);
        OnMouseDown(p, msg == WM_LBUTTONDBLCLK);
        return 0;
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP:
        // Clamp to the desktop so a drag past the edge stops at the last pixel.
        p.x = Limit(p.x, g.bounds.left, g.bounds.right - 1);
        p.y = Limit(p.y, g.bounds.top, g.bounds.bottom - 1);
        if (msg == WM_MOUSEMOVE) {
            OnMouseMove(p);
        } else {
            OnMouseUp(p);
            if (GetCapture() == hwnd) ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        // Capture taken away mid-press: a selection drag is dropped, a shape is finished.
        g.downId = g.grab == GRAB_ITEM ? g.downId : UI_NONE;
        if (g.grab != GRAB_NONE) GrabUp(g.cursor);
        else if (g.pressed) ClearSelection();
        return 0;
    case WM_RBUTTONUP:
        OnRightClick(p);
        return 0;
    case WM_MOUSEWHEEL:
        if (g.grab == GRAB_NONE && !g.pressed) OnWheel(GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    case WM_KEYDOWN:
        OnKey(hwnd, wp);
        return 0;
    case WM_CHAR:
        OnChar((wchar_t)wp);
        return 0;
    case WM_IME_STARTCOMPOSITION:
        PlaceInputMethod(hwnd);
        break;
    case WM_PRESS:
        Press((int)wp);
        return 0;
    case WM_DISPLAYCHANGE:
        OnDisplayChange();
        return 0;
    case WM_DPICHANGED:
        return 0;   // the window keeps its monitor rectangle in physical pixels
    case WM_CLOSE:
        Finish(OVERLAY_CANCEL);
        return 0;
    }
    if (LiteLookChanged(msg, wp, lp)) {
        LiteLookLoad(LITE_MODE_APP, &g_look);
        for (Panel* q : kPanels) q->stale = q->stalePlate = true;
        Invalidate(g.bounds);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---- lifetime ----

static void Cloak(HWND hwnd, BOOL on)
{
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &on, sizeof(on));
}

// Windows lets a process take the foreground only in some cases (for example when it
// received the last input). The daemon's keyboard hook does not count, so a plain
// SetForegroundWindow fails after the hotkey. A zero-distance mouse move injected by this
// process makes it the last input receiver; that is enough on Windows 10 and 11. The
// thread-input attach is the fallback. Returns the step that worked, 0 if none did.
static int TakeForeground(HWND hwnd)
{
    if (SetForegroundWindow(hwnd) && GetForegroundWindow() == hwnd) return 1;
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;   // dx = dy = 0: the cursor does not move
    SendInput(1, &in, sizeof(in));
    if (SetForegroundWindow(hwnd) && GetForegroundWindow() == hwnd) return 2;
    DWORD fg = GetWindowThreadProcessId(GetForegroundWindow(), nullptr), me = GetCurrentThreadId();
    if (fg && fg != me && AttachThreadInput(me, fg, TRUE)) {
        SetForegroundWindow(hwnd);
        AttachThreadInput(me, fg, FALSE);
        if (GetForegroundWindow() == hwnd) return 3;
    }
    return 0;
}

// The state and the paint buffers, without any window.
bool Setup(const OverlayInput* in)
{
    ZeroMemory(&g, sizeof(g));
    g.frames = in->frames;
    g.count = in->count;
    g.windows = in->windows;
    g.windowCount = in->windowCount;
    g.s = in->settings;
    g.exportNow = in->exportNow;
    g.exportCtx = in->exportCtx;
    g.others = in->others;
    g.mode = in->startMode;
    g.picked = g.pick = g.typedIndex = -1;
    g.capture.monitor = -1;
    g.pillT = g.glideT = 1;
    for (int i = 0; i < g.count; i++) {
        const RECT& r = g.frames[i].rc;
        UnionRect(&g.bounds, &g.bounds, &r);
        if (r.right - r.left > g.bandW) g.bandW = r.right - r.left;
        g.win[i].frame = &g.frames[i];
    }
    GetCursorPos(&g.cursor);
    LiteLookLoad(LITE_MODE_APP, &g_look);
    ToolsInit(g.s);
    g.tool = (g.s->defaultTool == TOOL_SELECT || ToolById(g.s->defaultTool)) ? g.s->defaultTool : TOOL_PEN;
    g.colorIndex = g.s->defaultColorIndex < g.s->paletteCount ? g.s->defaultColorIndex : 0;
    g.widthPx = g.s->widths[g.s->defaultWidthIndex];
    g.customColor = in->customColor & 0xFFFFFF;
    g.text = in->textStyle;
    if (g.text.size < 6 || g.text.size > 200) g.text.size = g.s->fontSize;
    g.dim = (int)((1 - g.s->dimOpacity) * 256 + .5f);

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = g.bandW;
    bi.bmiHeader.biHeight = -kBand;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    g.bandDC = CreateCompatibleDC(nullptr);
    g.bandBmp = g.bandDC ? CreateDIBSection(g.bandDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (g.bandBmp) g.bandOld = SelectObject(g.bandDC, g.bandBmp);
    g.band = (DWORD*)bits;
    g.mask = (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)g.bandW * kBand);
    return g.band && g.mask;
}

bool MakeWindow(int i)
{
    const RECT& r = g.frames[i].rc;
    // Layered, so that the compositor can fade the dimmed picture in without another paint.
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED, kClass, L"LiteShot", WS_POPUP, r.left, r.top,
                             r.right - r.left, r.bottom - r.top, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    g.win[i].hwnd = h;
    if (!h) {
        LogError(L"overlay window %d failed (%lu)", i, GetLastError());
        return false;
    }
    BOOL off = TRUE;
    DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
    return true;
}

static void ShowMonitor(int i)
{
    OverlayWindow& w = g.win[i];
    if (!w.frame->img.px || w.shown) return;
    // Cloaked while the first frame is drawn, so no empty window ever reaches the screen.
    w.fade = g_look.animations ? .15f : 1.f;
    Opacity(&w, w.fade);
    Cloak(w.hwnd, TRUE);
    ShowWindow(w.hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(w.hwnd);
    Cloak(w.hwnd, FALSE);
    w.shown = true;
}

// The other monitors, and then the keyboard: a change of the foreground would alter what is still to be grabbed.
static int ShowOthers(int first)
{
    g.others = nullptr;
    for (int i = 0; i < g.count; i++) ShowMonitor(i);
    InputMethod(false);
    const int step = TakeForeground(g.win[first].hwnd);
    SetFocus(g.win[first].hwnd);
    return step;
}

static void Loop(int first, int* foregroundStep)
{
    LARGE_INTEGER t0, t, f;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    bool moving = false;
    POINT lastCursor = g.cursor;
    while (!g.done) {
        MSG m;
        for (int n = 0; n < 64 && !g.done && PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); n++) {
            g.ateKey = false;
            DispatchMessageW(&m);
            if (!g.ateKey) TranslateMessage(&m);   // a character only from a key that did nothing else
        }
        if (g.done) break;
        if (g.others && WaitForSingleObject(g.others, 0) == WAIT_OBJECT_0) *foregroundStep = ShowOthers(first);
        QueryPerformanceCounter(&t);
        const double now = (t.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart, passed = now - g.now;
        g.now = now;
        moving = Tick(moving ? (float)passed : 0);
        PaintNow();
        if (GetCapture() || (moving && (g.cursor.x != lastCursor.x || g.cursor.y != lastCursor.y))) {
            SetCursor(CursorFor(g.cursor));
            lastCursor = g.cursor;
        }
        if (moving) {
            if (SUCCEEDED(DwmFlush())) continue;   // one step per frame of the screen
            Sleep(1);
            continue;
        }
        MsgWaitForMultipleObjectsEx(g.others ? 1 : 0, &g.others, UntilDue(), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}

OverlayAction OverlayRun(const OverlayInput* in, OverlayResult* out)
{
    ZeroMemory(out, sizeof(*out));
    bool ok = Setup(in);
    if (!ok) LogError(L"overlay GDI setup failed");
    WNDCLASSW wc = {};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = nullptr;   // WM_SETCURSOR picks it
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    g.prevForeground = GetForegroundWindow();
    for (int i = 0; ok && i < g.count; i++) ok = MakeWindow(i);
    ok = ok && (!in->waitFirst || in->waitFirst());
    if (!ok) {
        OverlayDestroy();
        return OVERLAY_FAILED;
    }
    // The window under the cursor comes first and takes the keyboard focus.
    const int first = in->waitFirst ? in->first : Limit(MonitorIndexAt(g.cursor), 0, g.count - 1);
    ShowMonitor(first);
    DwmFlush();   // returns after the compositor has shown the window
    QueryPerformanceCounter(&out->shown);
    if (!g.others) out->foregroundStep = ShowOthers(first);
    g.ready = true;
    Loop(first, &out->foregroundStep);
    FillResult(out);
    out->paints = g.paints;
    out->paintTicks = g.paintTicks;
    out->paintMaxTicks = g.paintMaxTicks;
    return g.action;
}

HWND OverlayOwnerWindow()
{
    return g.win[0].hwnd;
}

HWND OverlayWindowAt(POINT p)
{
    int i = MonitorIndexAt(p);
    return g.win[i < 0 ? 0 : i].hwnd;
}

void OverlayReleaseGraphics()
{
    EffectReset();   // the frames go next; cached blur pixels are not needed for the export
    for (Panel* p : kPanels) LayerFree(&p->layer);
    PanelShutdown();
    ToolbarFree();
    if (g.mask) HeapFree(GetProcessHeap(), 0, g.mask);
    if (g.bandBmp) {
        SelectObject(g.bandDC, g.bandOld);
        DeleteObject(g.bandBmp);
    }
    if (g.bandDC) DeleteDC(g.bandDC);
    if (g.rgnPaint) DeleteObject(g.rgnPaint);
    if (g.rgnAll) DeleteObject(g.rgnAll);
    if (g.rgnTmp) DeleteObject(g.rgnTmp);
    g.mask = nullptr;
    g.band = nullptr;
    g.bandBmp = nullptr;
    g.bandDC = nullptr;
    g.rgnPaint = g.rgnAll = g.rgnTmp = nullptr;
}

void OverlayDestroy()
{
    OverlayReleaseGraphics();
    g.done = true;
    g.typed.close();
    DocFree(&g.doc);
    ShapeFree(&g.live);
    ShapeFree(&g.before);
    ToolsShutdown();
    for (int i = 0; i < g.count; i++) {
        if (g.win[i].hwnd) DestroyWindow(g.win[i].hwnd);
        if (g.win[i].cross) DestroyCursor(g.win[i].cross);
        g.win[i].hwnd = nullptr;
        g.win[i].cross = nullptr;
    }
}
