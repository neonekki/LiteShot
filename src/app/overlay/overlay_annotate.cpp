#include "app/overlay/overlay_state.h"
// ---- annotation ----

// from: index of the changed shape, g.doc.count for the live one. Blurs below it do not show it.
void DirtyRect(const RECT& r, int from)
{
    UnionRect(&g.dirty, &g.dirty, &r);
    // A blur shows the shapes under it, and its effect spreads past their edges. A change
    // that touches a blur repaints the whole blur.
    for (bool grew = true; grew;) {
        grew = false;
        for (int i = from; i <= g.doc.count; i++) {
            const Shape* s = i < g.doc.count ? &g.doc.shapes[i] : g.liveActive ? &g.live : nullptr;
            RECT t, u;
            if (!s || s->tool != TOOL_BLUR || !IntersectRect(&t, &s->bounds, &g.dirty)) continue;
            UnionRect(&u, &g.dirty, &s->bounds);
            if (!EqualRect(&u, &g.dirty)) {
                g.dirty = u;
                grew = true;
            }
        }
    }
}

// A shape plus the room for its box and handles.
void DirtyShape(const Shape* s)
{
    RECT r = s->bounds;
    const int pad = Px(9, DpiAt(POINT{ r.left, r.top })) + 3;
    InflateRect(&r, pad, pad);
    DirtyRect(r, s == &g.live ? g.doc.count : (int)(s - g.doc.shapes));
}

void Unpick()
{
    if (g.picked >= 0 && g.picked < g.doc.count) DirtyShape(&g.doc.shapes[g.picked]);
    g.picked = -1;
}

// Typed characters belong to a text only while one is open, so letters stay shortcuts under every input method.
void InputMethod(bool on)
{
    typedef BOOL(WINAPI* AssociateFn)(HWND, HIMC, DWORD);
    static AssociateFn associate;
    if (!associate) {
        HMODULE dll = LoadLibraryExW(L"imm32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        associate = dll ? (AssociateFn)(void*)GetProcAddress(dll, "ImmAssociateContextEx") : nullptr;
    }
    for (int i = 0; associate && i < g.count; i++)
        if (g.win[i].hwnd) associate(g.win[i].hwnd, nullptr, on ? IACE_DEFAULT : 0);
}

void CaretMoved()
{
    if (!g.typed.text) return;
    DirtyShape(g.typed.text);
    g.caretOn = true;
    g.caretDue = g.now + GetCaretBlinkTime();
}

void OpenText(Shape* s, int index)
{
    g.typed.open(s);
    g.typedIndex = index;
    InputMethod(true);
    CaretMoved();
}

void CloseText()
{
    if (!g.typed.text) return;
    DirtyShape(g.typed.text);
    g.typed.close();
    InputMethod(false);
}

void CommitText()
{
    if (!g.typed.text) return;
    const int i = g.typedIndex;
    CloseText();
    if (i >= 0) {   // a placed text
        Shape* sh = &g.doc.shapes[i];
        if (!sh->len) {   // emptied: undo brings the text back as it was
            ShapeFree(sh);
            *sh = g.before;
            ZeroMemory(&g.before, sizeof(g.before));
            DocDelete(&g.doc, i);
            return;
        }
        const Shape& b = g.before;
        const bool same = sh->len == b.len && !memcmp(sh->text, b.text, (SIZE_T)b.len * sizeof(wchar_t)) &&
                          sh->color == b.color && sh->fontPx == b.fontPx && !lstrcmpiW(sh->face, b.face) &&
                          sh->bold == b.bold && sh->italic == b.italic && sh->underline == b.underline;
        if (same) ShapeFree(&g.before);
        else if (!DocModify(&g.doc, i, &g.before)) LogError(L"out of memory, no undo for this text");
        return;
    }
    g.liveActive = false;
    if (!g.live.len) ShapeFree(&g.live);
    else if (!DocAdd(&g.doc, &g.live)) LogError(L"out of memory, text dropped");
}

// Drops the shape being drawn, or what was typed since the text opened.
void DiscardLive()
{
    if (g.typed.text && g.typedIndex >= 0) {
        Shape* sh = g.typed.text;
        CloseText();
        ShapeFree(sh);
        *sh = g.before;
        ZeroMemory(&g.before, sizeof(g.before));
        DirtyShape(sh);
        return;
    }
    CloseText();
    if (g.liveActive) DirtyShape(&g.live);
    ShapeFree(&g.live);
    g.liveActive = false;
}

// Widths and the font size are in pixels at 100% scaling; a 125% monitor gets 25% more.
int StrokeWidth(POINT p)
{
    int w = Px(g.widthPx, DpiAt(p));
    return w < 1 ? 1 : w;
}

int FontPx(POINT p) { return Px(g.text.size, DpiAt(p)); }

void SetTool(int tool)
{
    CommitText();
    if (tool != TOOL_SELECT) Unpick();
    g.tool = tool;
}

DWORD CurrentColor()
{
    return g.colorIndex < g.s->paletteCount ? g.s->palette[g.colorIndex] : g.customColor;
}

// The text being typed or the picked shape: what the bar's options apply to.
Shape* StyleTarget()
{
    if (g.typed.text) return g.typed.text;
    return g.picked >= 0 && g.picked < g.doc.count ? &g.doc.shapes[g.picked] : nullptr;
}

// The bar shows the options of the shape that was just picked.
void AdoptStyle(const Shape* sh)
{
    if (sh->tool == TOOL_BLUR || sh->count <= 0) return;
    const int dpi = (int)DpiAt(sh->pts[0]);
    g.colorIndex = 0;
    while (g.colorIndex < g.s->paletteCount && g.s->palette[g.colorIndex] != sh->color) g.colorIndex++;
    if (g.colorIndex == g.s->paletteCount) g.customColor = sh->color;
    if (sh->tool == TOOL_TEXT) {
        lstrcpynW(g.text.face, sh->face, LF_FACESIZE);
        g.text.size = Limit(MulDiv(sh->fontPx, 96, dpi), 6, 200);
        g.text.bold = sh->bold;
        g.text.italic = sh->italic;
        g.text.underline = sh->underline;
    } else {
        g.widthPx = Limit(MulDiv(sh->width, 96, dpi), kMinStrokeWidth, kMaxStrokeWidth);
    }
}

void Pick(int i)
{
    if (i == g.picked) return;
    Unpick();
    if (i < 0) return;
    g.picked = i;
    DirtyShape(&g.doc.shapes[i]);
    AdoptStyle(&g.doc.shapes[i]);
}

void ApplyStyle(Shape* sh, bool color, bool width)
{
    DirtyShape(sh);
    if (color) sh->color = CurrentColor();
    if (width && sh->tool != TOOL_TEXT && sh->tool != TOOL_BLUR && sh->count > 0) sh->width = StrokeWidth(sh->pts[0]);
    ShapeUpdate(sh);
    DirtyShape(sh);
}

// Gives a text shape the bar's font, size, bold, italic and underline.
void ApplyText(Shape* sh)
{
    DirtyShape(sh);
    lstrcpynW(sh->face, g.text.face, LF_FACESIZE);
    sh->bold = g.text.bold;
    sh->italic = g.text.italic;
    sh->underline = g.text.underline;
    if (sh->count > 0) sh->fontPx = FontPx(sh->pts[0]);
    ShapeUpdate(sh);
    DirtyShape(sh);
}

void RestyleText()
{
    Restyle([](Shape* sh) {
        if (sh->tool == TOOL_TEXT) ApplyText(sh);
    });
}

void SetColor(int index)
{
    g.colorIndex = index;
    Restyle([](Shape* sh) { ApplyStyle(sh, true, false); });
}

void SetWidth(int w)
{
    w = Limit(w, kMinStrokeWidth, kMaxStrokeWidth);
    if (w == g.widthPx) return;
    g.widthPx = w;
    Restyle([](Shape* sh) { ApplyStyle(sh, false, true); });
}

void Undo(bool redo)
{
    if (g.typed.text) {
        DirtyShape(g.typed.text);
        g.typed.undo(redo);
        ShapeUpdate(g.typed.text);
        CaretMoved();
        return;
    }
    Unpick();
    RECT d = {};
    if (redo ? DocRedo(&g.doc, &d) : DocUndo(&g.doc, &d)) {
        InflateRect(&d, 2, 2);
        DirtyRect(d);
    }
}

// ---- modes, and the end ----

void SelectRect(const RECT& r)
{
    CommitText();
    g.sel = r;
    g.hasSel = true;
}

void ClearSelection()
{
    CommitText();
    Unpick();
    g.hasSel = false;
    g.dragging = false;
    g.pressed = false;
}


void SetMode(int mode)
{
    g.mode = mode;
    g.pick = -1;
    ClearSelection();
}

void Opacity(OverlayWindow* w, float a)
{
    SetLayeredWindowAttributes(w->hwnd, 0, (BYTE)(a * 255 + .5f), LWA_ALPHA);
}

void Finish(OverlayAction a)
{
    if (g.done) return;
    if (a != OVERLAY_CANCEL) CommitText();
    if (g.grab == GRAB_DRAW) DiscardLive();   // a shape still being dragged is not part of the result
    g.grab = GRAB_NONE;
    g.action = a;
    g.done = true;
    // Hand the foreground back to the window the user was in before hiding. Hiding the
    // foreground window otherwise lets Windows pick the next one, which can be the taskbar
    // for a moment, and the taskbar then flickers.
    if (g.prevForeground && IsWindow(g.prevForeground) && IsWindowVisible(g.prevForeground))
        SetForegroundWindow(g.prevForeground);
    if (a == OVERLAY_CANCEL && g_look.animations && g.ready) {   // the live screen comes back; clicks reach it already
        for (int i = 0; i < g.count; i++)
            if (g.win[i].shown)
                SetWindowLongPtrW(g.win[i].hwnd, GWL_EXSTYLE, GetWindowLongPtrW(g.win[i].hwnd, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
        LARGE_INTEGER t0, t, f;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&t0);
        for (float left = 1; left > 0;) {
            for (int i = 0; i < g.count; i++)
                if (g.win[i].shown) Opacity(&g.win[i], g.win[i].fade * left);
            if (FAILED(DwmFlush())) break;
            QueryPerformanceCounter(&t);
            left = 1 - (t.QuadPart - t0.QuadPart) * 1000.f / f.QuadPart / kFade;
        }
    }
    // No WM_QUIT: a message box shown later on this thread would close at once.
    for (int i = 0; i < g.count; i++)
        if (g.win[i].hwnd) ShowWindow(g.win[i].hwnd, SW_HIDE);
}

void FillResult(OverlayResult* out)
{
    out->selection = g.sel;
    out->mode = g.mode;
    out->customColor = g.customColor;
    out->textStyle = g.text;
    out->shapes = g.doc.shapes;
    out->shapeCount = g.doc.count;
}


void PaintNow()
{
    for (int i = 0; i < g.count; i++)
        if (g.win[i].shown) UpdateWindow(g.win[i].hwnd);
}

// Ends the overlay with action a, or for Save As and a Copy that keeps the overlay open,
// runs the export now and closes only when it says so.
void Act(OverlayAction a)
{
    if (g.done || g.exporting) return;
    bool inline_ = g.exportNow && (a == OVERLAY_SAVE_AS || (a == OVERLAY_COPY && !g.s->closeAfterCopy));
    if (!inline_) {
        Finish(a);
        return;
    }
    if (GetCapture()) ReleaseCapture();
    CommitText();
    if (g.grab == GRAB_DRAW) DiscardLive();
    g.grab = GRAB_NONE;
    g.pressed = g.dragging = false;
    CloseFlyout();
    Tick(kMove);   // no frame comes while a dialog is open
    PaintNow();
    OverlayResult now = {};
    FillResult(&now);
    // The Save As dialog is modal to one window; the others are disabled too so no click
    // reaches them. Disabling drops the keyboard focus, which is given back below.
    bool dialog = a == OVERLAY_SAVE_AS;
    HWND focus = GetFocus();
    const DWORD clip = GetClipboardSequenceNumber();
    g.exporting = true;
    if (dialog)
        for (int i = 0; i < g.count; i++) EnableWindow(g.win[i].hwnd, FALSE);
    bool close = g.exportNow(a, &now, g.exportCtx);
    if (dialog)
        for (int i = 0; i < g.count; i++) EnableWindow(g.win[i].hwnd, TRUE);
    g.exporting = false;
    if (close) {
        Finish(OVERLAY_DONE);
        return;
    }
    if (GetClipboardSequenceNumber() != clip) g.copiedUntil = g.now + 1000;
    if (!focus) {
        POINT c = { (g.sel.left + g.sel.right) / 2, (g.sel.top + g.sel.bottom) / 2 };
        focus = OverlayWindowAt(c);
    }
    SetForegroundWindow(focus);
    SetFocus(focus);
}

