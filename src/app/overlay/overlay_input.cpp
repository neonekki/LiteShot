#include "app/overlay/overlay_state.h"
// ---- input ----

static void SetCorner(POINT p)
{
    g.corner = p;
    g.sel.left = p.x < g.anchor.x ? p.x : g.anchor.x;
    g.sel.top = p.y < g.anchor.y ? p.y : g.anchor.y;
    g.sel.right = (p.x > g.anchor.x ? p.x : g.anchor.x) + 1;   // both end pixels are inside
    g.sel.bottom = (p.y > g.anchor.y ? p.y : g.anchor.y) + 1;
}

// The new selection while handle g.handle is dragged to p. The opposite edges stay put; the
// rectangle flips when the cursor crosses them.
static void ResizeSelection(POINT p)
{
    static const bool kL[8] = { 1, 0, 0, 0, 0, 0, 1, 1 }, kR[8] = { 0, 0, 1, 1, 1, 0, 0, 0 };
    static const bool kT[8] = { 1, 1, 1, 0, 0, 0, 0, 0 }, kB[8] = { 0, 0, 0, 0, 1, 1, 1, 0 };
    const RECT &f = g.fixedSel, &b = g.bounds;
    int x0 = f.left, x1 = f.right - 1, y0 = f.top, y1 = f.bottom - 1;
    int h = g.handle;
    // Handles sit one pixel outside the selection; the edge pixel is one step inward.
    int hx = p.x - g.grabDelta.x, hy = p.y - g.grabDelta.y;
    // The pointer can be up to a grip's reach away from the edge. Where it can go no further, the edge meets it.
    if (MonitorIndexAt(POINT{ p.x - 1, p.y }) < 0) hx = p.x - 1;
    if (MonitorIndexAt(POINT{ p.x + 1, p.y }) < 0) hx = p.x + 1;
    if (MonitorIndexAt(POINT{ p.x, p.y - 1 }) < 0) hy = p.y - 1;
    if (MonitorIndexAt(POINT{ p.x, p.y + 1 }) < 0) hy = p.y + 1;
    if (kL[h]) x0 = Limit(hx + 1, b.left, b.right - 1);
    if (kR[h]) x1 = Limit(hx - 1, b.left, b.right - 1);
    if (kT[h]) y0 = Limit(hy + 1, b.top, b.bottom - 1);
    if (kB[h]) y1 = Limit(hy - 1, b.top, b.bottom - 1);
    SetRect(&g.sel, x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, (x0 > x1 ? x0 : x1) + 1, (y0 > y1 ? y0 : y1) + 1);
}

static void MoveSelection(POINT p)
{
    const RECT &f = g.fixedSel, &b = g.bounds;
    g.sel = f;
    OffsetRect(&g.sel, Limit(p.x - g.last.x, b.left - f.left, b.right - f.right), Limit(p.y - g.last.y, b.top - f.top, b.bottom - f.bottom));
}

// Arrow keys: moves the selection, or with resize its right and bottom edges. Stops at the
// desktop's edges and at one pixel.
static void NudgeSelection(int dx, int dy, bool resize)
{
    RECT& r = g.sel;
    const RECT& b = g.bounds;
    if (resize) {
        r.right = Limit(r.right + dx, r.left + 1, b.right);
        r.bottom = Limit(r.bottom + dy, r.top + 1, b.bottom);
    } else {
        OffsetRect(&r, Limit(dx, b.left - r.left, b.right - r.right), Limit(dy, b.top - r.top, b.bottom - r.bottom));
    }
    g.mode = MODE_REGION;   // as after a handle drag
}

// Scales a pen stroke or a text from g.before, the corner opposite the dragged one staying put.
static void ScaleShape(Shape* sh, POINT p)
{
    const bool text = sh->tool == TOOL_TEXT;
    const int opposite = (g.handle + 2) % 4;
    POINT box[4], c[4];
    ShapeCorners(ShapeBox(g.before), box);
    ShapeCorners(text ? ShapeBox(g.before) : InflatedBox(g.before.pts, g.before.count, 0), c);
    const POINT from = c[g.handle], fix = c[opposite];
    const float w = (float)(from.x - fix.x), h = (float)(from.y - fix.y);
    const float sx = w ? 1 + (p.x - box[g.handle].x) / w : 1, sy = h ? 1 + (p.y - box[g.handle].y) / h : 1;
    if (!text) {
        for (int i = 0; i < sh->count; i++) {
            sh->pts[i].x = fix.x + (LONG)floorf((g.before.pts[i].x - fix.x) * sx + .5f);
            sh->pts[i].y = fix.y + (LONG)floorf((g.before.pts[i].y - fix.y) * sy + .5f);
        }
        ShapeUpdate(sh);
        return;
    }
    const UINT dpi = DpiAt(g.before.pts[0]);
    sh->fontPx = Limit((int)(g.before.fontPx * (sx > sy ? sx : sy) + .5f), Px(6, dpi), Px(200, dpi));
    ShapeUpdate(sh);
    ShapeCorners(ShapeBox(*sh), c);
    ShapeOffset(sh, fix.x - c[opposite].x, fix.y - c[opposite].y);
}

static void EditText(int i, POINT p)
{
    Unpick();
    ShapeFree(&g.before);
    if (!ShapeCopy(&g.before, &g.doc.shapes[i])) return;
    AdoptStyle(&g.doc.shapes[i]);
    OpenText(&g.doc.shapes[i], i);
    g.typed.select(g.typed.hit(p), g.typed.hit(p));
}

// A press inside a finished selection: draw, type, or pick a shape.
static void AnnotateDown(POINT p)
{
    if (g.tool == TOOL_SELECT) {
        const int h = ShapeHandleAt(p), i = h >= 0 ? g.picked : ShapeAt(p);
        Pick(i);
        g.last = p;
        if (i < 0) {   // an empty spot moves the selection
            g.grab = GRAB_SELECTION;
            g.fixedSel = g.sel;
            return;
        }
        ShapeFree(&g.before);
        if (!ShapeCopy(&g.before, &g.doc.shapes[i])) return;
        g.grab = h >= 0 ? GRAB_SHAPE_HANDLE : GRAB_MOVE;
        g.handle = h;
        return;
    }
    if (g.tool == TOOL_TEXT) {
        const int i = TextAt(p);
        if (i >= 0) {
            EditText(i, p);
            g.grab = GRAB_TEXT;
            return;
        }
    }
    const ITool* t = ToolById(g.tool);
    if (!t) return;
    Unpick();
    ShapeFree(&g.live);
    g.live.tool = g.tool;
    g.live.color = CurrentColor();
    g.live.width = StrokeWidth(p);
    g.live.fontPx = FontPx(p);
    lstrcpynW(g.live.face, g.text.face, LF_FACESIZE);
    g.live.bold = g.text.bold;
    g.live.italic = g.text.italic;
    g.live.underline = g.text.underline;
    g.live.filled = g.s->rectangleFilled;
    if (g.tool == TOOL_BLUR) {   // width is the block size or radius, scaled like the stroke widths
        g.live.width = Px(g.s->blurStrength, DpiAt(p));
        if (g.live.width < 1) g.live.width = 1;
        g.live.effect = g.s->blurMode;
    }
    t->Begin(&g.live, p);
    ShapeUpdate(&g.live);
    g.liveActive = g.live.count > 0;
    if (!g.liveActive) return;   // out of memory
    DirtyShape(&g.live);
    if (t->TakesText()) OpenText(&g.live, -1);
    else g.grab = GRAB_DRAW;
}

static POINT ClampToSel(POINT p)
{
    if (g.sel.right > g.sel.left) p.x = Limit(p.x, g.sel.left, g.sel.right - 1);
    if (g.sel.bottom > g.sel.top) p.y = Limit(p.y, g.sel.top, g.sel.bottom - 1);
    return p;
}

static void GrabMove(POINT p)
{
    if (g.grab == GRAB_ITEM) {
        DragItem(g.downId, p);
    } else if (g.grab == GRAB_HANDLE) {
        ResizeSelection(p);
    } else if (g.grab == GRAB_SELECTION) {
        MoveSelection(p);
    } else if (g.grab == GRAB_TEXT) {
        const int at = g.typed.hit(p);
        if (at == g.typed.caret) return;
        g.typed.select(g.typed.anchor, at);
        CaretMoved();
    } else if (g.grab == GRAB_DRAW) {
        const ITool* t = ToolById(g.live.tool);
        bool square = g.live.tool == TOOL_RECTANGLE;
        if ((square || g.live.tool == TOOL_ARROW) && Down(VK_SHIFT)) p = SnapPoint(g.live.pts[0], p, square);
        p = ClampToSel(p);
        if (g.live.tool == TOOL_PEN) {
            t->Drag(&g.live, p);
            ShapeUpdate(&g.live);
            DirtyRect(PenTail(&g.live), g.doc.count);   // a stroke only grows at its end
        } else {
            DirtyShape(&g.live);
            t->Drag(&g.live, p);
            ShapeUpdate(&g.live);
            DirtyShape(&g.live);
        }
    } else if (g.grab == GRAB_MOVE || g.grab == GRAB_SHAPE_HANDLE) {
        Shape* sh = &g.doc.shapes[g.picked];
        if (g.grab == GRAB_SHAPE_HANDLE) p = ClampToSel(p);
        if (p.x == g.last.x && p.y == g.last.y) return;
        DirtyShape(sh);
        if (g.grab == GRAB_MOVE) {
            ShapeOffset(sh, p.x - g.last.x, p.y - g.last.y);
        } else if (POINT own[kMaxHandles]; ToolById(sh->tool)->Handles(sh, own)) {
            ToolById(sh->tool)->MoveHandle(sh, g.handle, p);
            ShapeUpdate(sh);
        } else {
            ScaleShape(sh, p);
        }
        g.last = p;
        DirtyShape(sh);
    }
}

static bool SameShape(const Shape* a, const Shape* b)
{
    return a->count == b->count && !memcmp(a->pts, b->pts, a->count * sizeof(POINT)) && a->color == b->color &&
           a->width == b->width && a->fontPx == b->fontPx;
}

static void LogDrag()
{
    if (g.dragPaints > 1)
        LogDebug(L"drag: %d frames in %d ms, longest gap %d ms", g.dragPaints, (int)(g.dragLast - g.dragStart), (int)(g.dragGap + .5));
}

void GrabUp(POINT p)
{
    const int grab = g.grab;
    GrabMove(p);
    g.grab = GRAB_NONE;
    if (grab == GRAB_HANDLE) {
        // A resized window or monitor selection is a region now ({mode} in file names).
        if (!EqualRect(&g.sel, &g.fixedSel)) g.mode = MODE_REGION;
    } else if (grab == GRAB_SELECTION) {
        if (!EqualRect(&g.sel, &g.fixedSel)) g.mode = MODE_REGION;
    } else if (grab == GRAB_DRAW) {
        const ITool* t = ToolById(g.live.tool);
        DirtyShape(&g.live);
        bool keep = t->End(&g.live);
        ShapeUpdate(&g.live);
        DirtyShape(&g.live);
        g.liveActive = false;
        if (!keep) ShapeFree(&g.live);
        else if (!DocAdd(&g.doc, &g.live)) LogError(L"out of memory, shape dropped");
    } else if (grab == GRAB_MOVE || grab == GRAB_SHAPE_HANDLE || (grab == GRAB_ITEM && g.record)) {
        g.record = false;
        if (SameShape(&g.doc.shapes[g.picked], &g.before)) ShapeFree(&g.before);
        else DocModify(&g.doc, g.picked, &g.before);
        AdoptStyle(&g.doc.shapes[g.picked]);
    }
    g.downId = UI_NONE;
    LogDrag();
}

// A press on a bar. Its buttons act when the button comes up on them again, sliders at once.
static void BarDown(int on, const Item* it, POINT p)
{
    if (on == ON_FLYOUT) {
        const RECT t = ListThumb(&g.fly);
        if (!it && !IsRectEmpty(&t) && p.x >= t.left) {
            if (!PtInRect(&t, p)) g.grabDelta.y = (t.bottom - t.top) / 2;   // the thumb jumps to the pointer
            else g.grabDelta.y = p.y - t.top;
            g.grab = GRAB_ITEM;
            g.downId = UI_THUMB;
            DragItem(UI_THUMB, p);
            return;
        }
    }
    if (!it || it->off) return;
    g.downOn = on;
    g.downId = it->id;
    if (it->look != LOOK_SPECTRUM && it->look != LOOK_HUE && it->look != LOOK_SLIDER) return;
    g.grab = GRAB_ITEM;
    ShapeFree(&g.before);
    g.record = !g.typed.text && g.picked >= 0 && ShapeCopy(&g.before, &g.doc.shapes[g.picked]);
    DragItem(it->id, p);
}

void OnMouseDown(POINT p, bool twice)
{
    g.cursor = p;
    g.pick = -1;
    g.dragPaints = 0;
    g.dragStart = g.now;
    g.dragGap = 0;
    SetFocusItem(ON_NONE, UI_NONE);
    const Item* it;
    const int on = BarAt(p, &it);
    if (on != ON_NONE) {   // a bar's own padding swallows the click too
        if (on != ON_FLYOUT && g.fly.p.up && !(it && it->id == g.fly.opener)) CloseFlyout();
        BarDown(on, it, p);
        return;
    }
    if (g.fly.p.up) {   // a click outside an open menu only closes it
        CloseFlyout();
        return;
    }
    if (g.typed.text) {
        RECT box = ShapeBox(*g.typed.text);
        InflateRect(&box, Px(4, DpiAt(p)), Px(4, DpiAt(p)));
        if (PtInRect(&box, p)) {
            const int at = g.typed.hit(p);
            if (twice) g.typed.selectWord(at);
            else g.typed.select(Down(VK_SHIFT) ? g.typed.anchor : at, at);
            if (!twice) g.grab = GRAB_TEXT;
            CaretMoved();
        } else {   // a click anywhere else finishes the text
            CommitText();
        }
        return;
    }
    const int h = SelHandleAt(p);
    if (h >= 0) {
        Unpick();
        g.grab = GRAB_HANDLE;
        g.handle = h;
        g.fixedSel = g.sel;
        POINT hp = HandlePoint(g.sel, h);
        g.grabDelta = POINT{ p.x - hp.x, p.y - hp.y };
        return;
    }
    if (Finished() && PtInRect(&g.sel, p)) {
        if (twice && g.tool == TOOL_SELECT) {   // a text opens; an empty spot confirms
            const int i = ShapeAt(p);
            if (i < 0) {
                Finish(OVERLAY_CONFIRM);
                return;
            }
            if (g.doc.shapes[i].tool == TOOL_TEXT) {
                EditText(i, p);
                g.typed.selectWord(g.typed.caret);
                return;
            }
        }
        AnnotateDown(p);
        return;
    }
    Unpick();
    g.pressed = true;
    g.dragging = false;
    g.anchor = p;
    if (g.mode == MODE_REGION) {   // region shows the selection from the first pixel
        g.hasSel = false;
        g.dragging = true;
        SetCorner(p);
    }
}

static bool Moved(POINT p) { return abs(p.x - g.anchor.x) > kDragThreshold || abs(p.y - g.anchor.y) > kDragThreshold; }

void OnMouseMove(POINT p)
{
    if (p.x != g.cursor.x || p.y != g.cursor.y) g.pick = -1;
    g.cursor = p;
    if (g.grab != GRAB_NONE) {
        GrabMove(p);
    } else if (g.dragging) {
        SetCorner(p);
    } else if (g.pressed && Moved(p)) {   // a drag in Window or Full screen mode selects a region instead
        g.mode = MODE_REGION;
        g.hasSel = false;
        g.dragging = true;
        SetCorner(p);
    }
}

void OnMouseUp(POINT p)
{
    g.cursor = p;
    if (g.grab != GRAB_NONE) {
        GrabUp(p);
        return;
    }
    if (g.downId) {
        const Item* it;
        const bool same = BarAt(p, &it) == g.downOn && it && it->id == g.downId;
        const int id = g.downId;
        g.downId = UI_NONE;
        if (same) Press(id);
        return;
    }
    if (!g.pressed) return;
    const bool wasDrag = g.dragging;
    g.pressed = g.dragging = false;
    if (wasDrag) {
        SetCorner(p);
        g.hasSel = Moved(p);
        LogDrag();
        return;
    }
    RECT r;
    g.hasSel = false;
    if (Highlight(&r)) SelectRect(r);
}

// ---- keyboard ----

// To the next item: in the open menu, else in the bar.
static void MoveFocus(int dir)
{
    const int on = g.fly.p.up ? ON_FLYOUT : g.bar.up ? ON_EDIT : ON_CAPTURE;
    const Panel* p = PanelOf(on);
    if (!p->up) return;
    int i = dir > 0 ? -1 : p->count;
    for (int k = 0; g.focusOn == on && k < p->count; k++)
        if (p->items[k].id == g.focusId) i = k;
    for (int n = 0; n < p->count; n++) {
        i = (i + dir + p->count) % p->count;
        if (!ItemFocusable(p->items[i])) continue;
        SetFocusItem(on, p->items[i].id);
        return;
    }
}

static void FocusRow(int row)
{
    row = Limit(row, 0, g.fly.total - 1);
    ListReveal(&g.fly, row);
    g.flyNew = true;
    Targets();   // the row must be there before it can have the focus
    SetFocusItem(ON_FLYOUT, UI_ROW + row);
}

static int CurrentRow()
{
    if (g.focusOn == ON_FLYOUT && g.focusId >= UI_ROW) return g.focusId - UI_ROW;
    const Panel& p = g.fly.p;
    for (int i = 0; i < p.count; i++)
        if (p.items[i].on) return p.items[i].id - UI_ROW;
    return g.fly.first;
}

// Arrow keys on a slider or the color field.
static void Nudge(int id, int dx, int dy)
{
    Flyout& f = g.fly;
    if (id == UI_WIDTH) {
        SetWidth(g.widthPx + dx + dy);
        return;
    }
    if (id == UI_HUE) {
        f.hue = Limit((int)f.hue + 4 * (dx + dy), 0, 359) + 0.f;
    } else {
        f.sat = Unit(f.sat + dx * .02f, 0, 1);
        f.val = Unit(f.val + dy * .02f, 0, 1);
    }
    TakeCustomColor();
    Restyle([](Shape* sh) { ApplyStyle(sh, true, false); });
}

// Keys for the bars. False: the key is not for them.
static bool BarKey(WPARAM vk)
{
    if (vk == VK_TAB) {
        MoveFocus(Down(VK_SHIFT) ? -1 : 1);
        return true;
    }
    const Item* it = Focused();
    if (!g.fly.p.up && !it) return false;
    const int dx = vk == VK_RIGHT ? 1 : vk == VK_LEFT ? -1 : 0, dy = vk == VK_UP ? 1 : vk == VK_DOWN ? -1 : 0;
    if (ListOpen()) {
        const int row = CurrentRow(), page = g.fly.rows;
        if (dy) FocusRow(g.focusOn == ON_FLYOUT ? row - dy : row);
        else if (vk == VK_PRIOR || vk == VK_NEXT) FocusRow(row + (vk == VK_NEXT ? page : -page));
        else if (vk == VK_HOME || vk == VK_END) FocusRow(vk == VK_END ? g.fly.total : 0);
        if (dy || (vk >= VK_PRIOR && vk <= VK_HOME)) return true;
    }
    if (it && (dx || dy) && (it->look == LOOK_SLIDER || it->look == LOOK_HUE || it->look == LOOK_SPECTRUM)) {
        const int id = it->id;
        Nudge(id, dx, dy);
        Notify(EVENT_OBJECT_VALUECHANGE, g.focusOn, id);
        return true;
    }
    if (it && vk == VK_DOWN && it->opens && !g.fly.p.up) {
        Press(it->id);
        return true;
    }
    if (dx || dy) {
        MoveFocus(dx > 0 || dy < 0 ? 1 : -1);
        return true;
    }
    if (it && (vk == VK_RETURN || (vk == VK_SPACE && !ListOpen()))) {
        const int id = it->id;
        const bool opens = it->opens;
        if (ItemFocusable(*it)) Press(id);
        if (opens && g.fly.p.up && !g.done) {   // on into the menu that opened
            Targets();
            if (ListOpen()) FocusRow(CurrentRow());
            else MoveFocus(1);
        }
        return true;
    }
    return false;
}

static bool CopyText(HWND hwnd)
{
    const SIZE_T n = (SIZE_T)(g.typed.to() - g.typed.from());
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (2 * n + 1) * sizeof(wchar_t));
    wchar_t* out = mem ? (wchar_t*)GlobalLock(mem) : nullptr;
    if (!out) {
        if (mem) GlobalFree(mem);
        return false;
    }
    for (const wchar_t *t = g.typed.text->text + g.typed.from(), *end = t + n; t < end; t++) {
        if (*t == L'\n') *out++ = L'\r';
        *out++ = *t;
    }
    *out = 0;
    GlobalUnlock(mem);
    bool ok = false;
    if (OpenClipboard(hwnd)) {
        ok = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, mem);
        CloseClipboard();
    }
    if (!ok) GlobalFree(mem);
    return ok;
}

static void PasteText(HWND hwnd)
{
    const int kMost = 4000;   // characters of one paste; a screenshot holds no more
    if (!OpenClipboard(hwnd)) return;
    HANDLE mem = GetClipboardData(CF_UNICODETEXT);
    const wchar_t* t = mem ? (const wchar_t*)GlobalLock(mem) : nullptr;
    if (t) {
        const SIZE_T cap = GlobalSize(mem) / sizeof(wchar_t);
        static wchar_t clean[kMost];
        int n = 0;
        for (SIZE_T i = 0; i < cap && t[i] && n < kMost; i++) {
            if (t[i] == L'\r') continue;
            clean[n++] = t[i] >= 0x20 || t[i] == L'\n' ? t[i] : L' ';
        }
        GlobalUnlock(mem);
        g.typed.insert(clean, n);
    }
    CloseClipboard();
}

// Keys of the text being typed. False: the key is not for it.
static bool TextKey(HWND hwnd, WPARAM vk, bool ctrl, bool shift)
{
    TextEdit& t = g.typed;
    DirtyShape(t.text);
    int move = -1;
    switch (vk) {
    case VK_LEFT: move = ctrl ? TEXT_WORD_LEFT : TEXT_LEFT; break;
    case VK_RIGHT: move = ctrl ? TEXT_WORD_RIGHT : TEXT_RIGHT; break;
    case VK_UP: move = TEXT_UP; break;
    case VK_DOWN: move = TEXT_DOWN; break;
    case VK_HOME: move = ctrl ? TEXT_TOP : TEXT_HOME; break;
    case VK_END: move = ctrl ? TEXT_BOTTOM : TEXT_END; break;
    case VK_BACK: t.erase(-1, ctrl); break;
    case VK_DELETE:
        if (shift && t.selected()) CopyText(hwnd);
        t.erase(1, ctrl);
        break;
    case VK_INSERT:
        if (ctrl && t.selected()) CopyText(hwnd);
        else if (shift) PasteText(hwnd);
        break;
    default:
        if (!ctrl) return false;
        if (vk == 'A') t.select(0, t.text->len);
        else if (vk == 'V') PasteText(hwnd);
        else if ((vk == 'C' || vk == 'X') && t.selected()) {
            if (CopyText(hwnd) && vk == 'X') t.erase(1, false);
        } else if (vk == 'Z' || vk == 'Y') t.undo(vk == 'Y' || shift);
        else return false;
    }
    if (move >= 0) t.move((TextMove)move, shift);
    ShapeUpdate(t.text);
    CaretMoved();
    return true;
}

// Letters typed into an open list go to the first row that starts with them.
static void TypeAhead(wchar_t ch)
{
    if (g.now - g.typeTime > 1000) g.typeLen = 0;
    g.typeTime = g.now;
    if (ch < 0x20 || ch == 0x7F || g.typeLen >= LF_FACESIZE - 1) return;
    g.typeAhead[g.typeLen++] = ch;
    g.typeAhead[g.typeLen] = 0;
    const int row = ListFind(&g.fly, g.typeAhead);
    if (row >= 0) FocusRow(row);
}

void OnChar(wchar_t ch)
{
    if (ListOpen()) {
        TypeAhead(ch);
        return;
    }
    if (!g.typed.text || g.focusId || g.grab != GRAB_NONE) return;
    if (ch == L'\r' && !Down(VK_SHIFT)) {
        CommitText();
        return;
    }
    if (ch == L'\r') ch = L'\n';
    else if (ch < 0x20 || ch == 0x7F) return;
    DirtyShape(g.typed.text);
    g.typed.insert(&ch, 1);
    ShapeUpdate(g.typed.text);
    CaretMoved();
}

// Arrow keys before anything is selected. Region: a selection to start from. Window: the next window.
static void KeyboardSelect(int dir)
{
    if (g.mode == MODE_WINDOW) {
        RECT now;
        int i = g.pick;
        if (i < 0) i = Highlight(&now) ? WindowsHitTest(g.windows, g.windowCount, g.cursor) : dir > 0 ? -1 : g.windowCount;
        if (g.windowCount > 0) g.pick = (i + dir + g.windowCount) % g.windowCount;
    } else if (g.mode == MODE_REGION) {
        const RECT& m = g.frames[Limit(MonitorIndexAt(g.cursor), 0, g.count - 1)].rc;
        const int w = (m.right - m.left) / 4, h = (m.bottom - m.top) / 4;
        SelectRect(RECT{ m.left + w, m.top + h, m.right - w, m.bottom - h });
    }
}

static void Escape()
{
    if (g.fly.p.up && g.grab == GRAB_NONE) CloseFlyout();
    else if (g.typed.text && g.focusId) SetFocusItem(ON_NONE, UI_NONE);   // back to typing
    else if (g.typed.text) DiscardLive();
    else Finish(OVERLAY_CANCEL);
}

void OnKey(HWND hwnd, WPARAM vk)
{
    const bool ctrl = Down(VK_CONTROL) && !Down(VK_MENU), shift = Down(VK_SHIFT);   // Alt Gr types characters
    g.ateKey = true;
    if (vk == VK_ESCAPE) {
        Escape();
        return;
    }
    if (g.grab != GRAB_NONE) return;   // mid-drag only Esc counts
    if (BarKey(vk)) return;
    const bool textBar = Finished() && Ui().inkFor == TOOL_TEXT;
    if (ctrl && !shift && textBar && (vk == 'B' || vk == 'I' || vk == 'U')) {
        const bool open = g.fly.p.up;
        Press(vk == 'B' ? UI_BOLD : vk == 'I' ? UI_ITALIC : UI_UNDERLINE);
        g.fly.p.up = open;
        return;
    }
    if (g.typed.text) {
        if (TextKey(hwnd, vk, ctrl, shift)) return;
        if (!ctrl || (vk != 'C' && vk != 'S')) {
            g.ateKey = false;   // it arrives as WM_CHAR
            return;
        }
        CommitText();   // the copied or saved picture has the text in it
    }
    const int dx = vk == VK_LEFT ? -1 : vk == VK_RIGHT, dy = vk == VK_UP ? -1 : vk == VK_DOWN;
    if (g.pressed) {
        return;
    } else if (ctrl && vk == 'C') {
        if (Finished()) Act(OVERLAY_COPY);   // Finish from the keyboard; Enter does not finish
    } else if (ctrl && vk == 'S') {
        if (Finished()) Act(shift ? OVERLAY_SAVE_AS : OVERLAY_SAVE);
    } else if (ctrl && (vk == 'Y' || vk == 'Z')) {
        Undo(vk == 'Y' || shift);
    } else if ((vk == VK_DELETE || vk == VK_BACK) && Finished()) {
        const int i = g.picked;
        Unpick();
        if (i >= 0) DocDelete(&g.doc, i);
        else if (vk == VK_DELETE) ClearSelection();
    } else if (dx || dy) {
        const int by = ctrl ? 10 : 1;
        if (Finished()) NudgeSelection(dx * by, dy * by, shift);
        else KeyboardSelect(dx + dy);
    } else if (ctrl) {
        return;
    } else if (vk == VK_RETURN) {
        RECT r;
        if (!Finished() && Highlight(&r)) SelectRect(r);
    } else if (vk >= '1' && vk <= (WPARAM)('1' + g.s->paletteCount)) {   // the last digit is the custom color
        SetColor((int)(vk - '1'));
    } else if (vk == 'R' || vk == 'W' || vk == 'F') {
        Press(vk == 'R' ? UI_REGION : vk == 'W' ? UI_WINDOW : UI_FULL);
    } else {
        int tool = vk == 'V' ? TOOL_SELECT : -1;
        for (int i = 0; i < ToolCount() && tool < 0; i++)
            if ((WPARAM)ToolAt(i)->Key() == vk) tool = ToolAt(i)->Id();
        if (tool >= 0) SetTool(tool);
        else g.ateKey = false;
    }
}

void OnWheel(int delta)
{
    g.wheel += delta;   // a precise touchpad sends parts of a notch
    const int notches = g.wheel / WHEEL_DELTA;
    g.wheel -= notches * WHEEL_DELTA;
    if (!notches) return;
    if (ListOpen() && PtInRect(&g.fly.p.box, g.cursor)) {
        g.fly.first = Limit(g.fly.first - 3 * notches, 0, g.fly.total - g.fly.rows);
        g.flyNew = true;
        return;
    }
    if (!Finished()) return;
    if (Ui().inkFor == TOOL_TEXT) {   // the size list, step by step
        int size = g.text.size;
        for (int i = 0; i < abs(notches); i++) size = SizeStep(size, notches);
        if (size == g.text.size) return;
        g.text.size = size;
        RestyleText();
        return;
    }
    // 1 px steps up to 10, 2 px up to 20, 4 px above: the slider's range in about 25 notches.
    int w = g.widthPx;
    for (int i = 0; i < abs(notches); i++) {
        if (notches > 0) w += w < 10 ? 1 : w < 20 ? 2 : 4;
        else w -= w <= 10 ? 1 : w <= 20 ? 2 : 4;
    }
    SetWidth(w);
}

void OnRightClick(POINT p)
{
    const Item* it;
    if (g.pressed || g.grab != GRAB_NONE || BarAt(p, &it)) return;
    if (g.fly.p.up) CloseFlyout();
    else if (g.typed.text) CommitText();
    else if (g.picked >= 0) Unpick();
    else if (g.hasSel) ClearSelection();
    else Finish(OVERLAY_CANCEL);
}

// ---- the pointer ----

// A white cross with a dark outline: Windows' own inverts what is under it and disappears on gray.
static HCURSOR MakeCross(UINT dpi)
{
    wchar_t own[MAX_PATH] = L"";
    DWORD size = sizeof(own);
    RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"Crosshair", RRF_RT_REG_SZ, nullptr, own, &size);
    const HCURSOR system = LoadCursorW(nullptr, IDC_CROSS);
    if (own[0]) return system;   // the user chose one
    const int base = Limit((int)LiteRegDword(L"Control Panel\\Cursors", L"CursorBaseSize", 32), 32, 256);
    const int scale = MulDiv(base, (int)dpi, 32), arm = MulDiv(11, scale, 96), w = MulDiv(1, scale, 96), n = 2 * arm + w + 2;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = n;
    bi.bmiHeader.biHeight = -n;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0), mask = CreateBitmap(n, n, 1, 1, nullptr);
    HCURSOR cross = nullptr;
    if (color && mask) {
        for (int y = 0; y < n; y++)
            for (int x = 0; x < n; x++) {
                const int c = arm + 1;   // the cross' first row and column
                const bool line = (x >= c && x < c + w && y > 0 && y < n - 1) || (y >= c && y < c + w && x > 0 && x < n - 1);
                const bool edge = (x >= c - 1 && x <= c + w) || (y >= c - 1 && y <= c + w);
                ((DWORD*)bits)[y * n + x] = line ? 0xFFFFFFFF : edge ? 0xB0000000 : 0;
            }
        ICONINFO info = { FALSE, (DWORD)(arm + 1 + (w - 1) / 2), (DWORD)(arm + 1 + (w - 1) / 2), mask, color };
        cross = CreateIconIndirect(&info);
    }
    if (color) DeleteObject(color);
    if (mask) DeleteObject(mask);
    return cross ? cross : system;
}

HCURSOR CursorFor(POINT p)
{
    const Item* it;
    LPCWSTR id = IDC_ARROW;
    bool cross = false;
    if (g.grab == GRAB_ITEM || g.downId || (g.grab == GRAB_NONE && !g.pressed && (BarAt(p, &it) || g.fly.p.up))) {
        id = IDC_ARROW;
    } else if (g.grab == GRAB_TEXT || (g.typed.text && PtInRect(&g.typed.text->bounds, p))) {
        id = IDC_IBEAM;
    } else if (g.grab == GRAB_MOVE || g.grab == GRAB_SELECTION) {
        id = IDC_SIZEALL;
    } else if (g.grab == GRAB_DRAW) {
        cross = true;
    } else if (const int h = g.grab == GRAB_HANDLE ? g.handle : g.grab ? -1 : SelHandleAt(p); h >= 0) {
        static const LPCWSTR kSize[4] = { IDC_SIZENWSE, IDC_SIZENS, IDC_SIZENESW, IDC_SIZEWE };
        id = kSize[h % 4];
    } else if (Finished() && PtInRect(&g.sel, p)) {
        const int k = g.tool == TOOL_SELECT ? g.grab == GRAB_SHAPE_HANDLE ? g.handle : ShapeHandleAt(p) : -1;
        if (k >= 0) id = g.doc.shapes[g.picked].tool == TOOL_ARROW ? IDC_CROSS : k % 2 ? IDC_SIZENESW : IDC_SIZENWSE;
        else if (g.tool == TOOL_SELECT) id = IDC_SIZEALL;
        else if (g.tool == TOOL_TEXT) id = IDC_IBEAM;
        else cross = true;
    } else {
        cross = g.mode == MODE_REGION || g.dragging;
    }
    if (!cross) return LoadCursorW(nullptr, id);
    const int m = Limit(MonitorIndexAt(p), 0, g.count - 1);
    if (!g.win[m].cross) g.win[m].cross = MakeCross(g.frames[m].dpi);
    return g.win[m].cross;
}

