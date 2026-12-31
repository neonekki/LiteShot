#include "app/overlay/overlay_state.h"
// ---- the bars ----

UiState Ui()
{
    UiState u;
    ZeroMemory(&u, sizeof(u));
    const Shape* sh = StyleTarget();
    u.mode = g.mode;
    u.tool = g.tool;
    u.inkFor = sh ? sh->tool : g.tool;
    u.colorIndex = g.colorIndex;
    u.color = CurrentColor();
    u.custom = g.customColor;
    u.width = g.widthPx;
    lstrcpynW(u.text.face, g.text.face[0] ? g.text.face : g.s->font, LF_FACESIZE);
    u.text.size = g.text.size;
    u.text.bold = g.text.bold;
    u.text.italic = g.text.italic;
    u.text.underline = g.text.underline;
    u.canUndo = g.typed.text || DocCanUndo(&g.doc);
    u.canRedo = !g.typed.text && DocCanRedo(&g.doc);
    u.copied = g.now < g.copiedUntil;
    return u;
}

void Notify(DWORD event, int on, int id)
{
    const Panel* p = PanelOf(on);
    HWND hwnd = p ? g.win[p->monitor].hwnd : nullptr;
    long child = 0;
    for (int o = ON_CAPTURE; hwnd && o <= on; o++) {   // counts as AccessGet does
        const Panel* q = PanelOf(o);
        for (int i = 0; q->up && q->monitor == p->monitor && i < q->count; i++) {
            if (!q->items[i].id) continue;
            child++;
            if (o == on && q->items[i].id == id) {
                NotifyWinEvent(event, hwnd, OBJID_CLIENT, child);
                return;
            }
        }
    }
}

void SetFocusItem(int on, int id)
{
    if (g.focusOn == on && g.focusId == id) return;
    if (Panel* p = PanelOf(g.focusOn)) p->stale = true;
    g.focusOn = id ? on : ON_NONE;
    g.focusId = id;
    Panel* p = PanelOf(g.focusOn);
    if (!p) return;
    p->stale = true;
    if (GetFocus() && GetFocus() != g.win[p->monitor].hwnd) SetFocus(g.win[p->monitor].hwnd);
    Notify(EVENT_OBJECT_FOCUS, on, id);
}

void OpenFlyout(int kind, int opener)
{
    if (g.fly.p.up && g.fly.opener == opener) {
        CloseFlyout();
        return;
    }
    Flyout& f = g.fly;
    f.kind = kind;
    f.opener = opener;
    f.first = 0;
    f.p.up = true;
    f.p.count = 0;
    f.p.show = f.p.alpha = 0;
    g.flyNew = true;
    g.typeLen = 0;
    if (kind == FLY_INK && HsvToRgb(f.hue, f.sat, f.val) != g.customColor) RgbToHsv(g.customColor, &f.hue, &f.sat, &f.val);
}

void PickRow(int row)
{
    if (g.fly.kind == FLY_FONTS) {
        if (!FontAt(row)[0]) return;
        lstrcpynW(g.text.face, FontAt(row), LF_FACESIZE);
    } else if (SizeAt(row)) {
        g.text.size = SizeAt(row);
    }
    RestyleText();
}

// What a button does, for the mouse, the keyboard and screen readers.
void Press(int id)
{
    const Panel* from = g.fly.p.up ? &g.fly.p : g.bar.up ? &g.bar : &g.capture;
    const int here = Limit(from->monitor, 0, g.count - 1);
    switch (id) {
    case UI_MODE_MENU: OpenFlyout(FLY_MODES, id); return;
    case UI_FULL_MENU: OpenFlyout(FLY_SCREENS, id); return;
    case UI_INK: OpenFlyout(FLY_INK, id); return;
    case UI_FONT: OpenFlyout(FLY_FONTS, id); return;
    case UI_FONT_SIZE: OpenFlyout(FLY_SIZES, id); return;
    case UI_SAVE_MENU: OpenFlyout(FLY_SAVE, id); return;
    case UI_MORE: OpenFlyout(FLY_MORE, id); return;
    case UI_SPECTRUM:
    case UI_HUE:
    case UI_WIDTH: return;
    }
    if (id >= UI_COLOR && id < UI_SCREEN) {   // the flyout stays open: several colors can be tried
        SetColor(id - UI_COLOR);
        return;
    }
    CloseFlyout();
    if (id == UI_REGION) SetMode(MODE_REGION);
    else if (id == UI_WINDOW) SetMode(MODE_WINDOW);
    else if (id == UI_FULL) {
        SetMode(MODE_FULLSCREEN);
        SelectRect(g.s->fullscreenDefaultTarget == FS_ALL ? g.bounds : g.frames[here].rc);
    } else if (id >= UI_SCREEN && id < UI_ROW) {
        const int n = id - UI_SCREEN;
        SetMode(MODE_FULLSCREEN);
        SelectRect(n == 0 ? g.frames[here].rc : n <= g.count ? g.frames[n - 1].rc : g.bounds);
    } else if (id == UI_CLOSE) Finish(OVERLAY_CANCEL);
    else if (id == UI_COPY) Act(OVERLAY_COPY);
    else if (id == UI_SAVE) Act(OVERLAY_SAVE);
    else if (id == UI_SAVE_AS) Act(OVERLAY_SAVE_AS);
    else if (id == UI_UNDO) Undo(false);
    else if (id == UI_REDO) Undo(true);
    else if (id == UI_BOLD || id == UI_ITALIC || id == UI_UNDERLINE) {
        bool& flag = id == UI_BOLD ? g.text.bold : id == UI_ITALIC ? g.text.italic : g.text.underline;
        flag = !flag;
        RestyleText();
    } else if (id >= UI_ROW) PickRow(id - UI_ROW);
    else if (id >= UI_TOOL && id < UI_COLOR) SetTool(id - UI_TOOL);
    if (!g.done && g.focusId) Notify(EVENT_OBJECT_STATECHANGE, g.focusOn, g.focusId);
}

void TakeCustomColor()
{
    g.customColor = HsvToRgb(g.fly.hue, g.fly.sat, g.fly.val);
    g.colorIndex = g.s->paletteCount;
    g.fly.p.stale = true;   // the marker can move without changing the color
}

// Moves a slider, the color field or the list's scroll bar to p, without an undo step: GrabUp makes one of the whole drag.
void DragItem(int id, POINT p)
{
    Flyout& f = g.fly;
    if (id == UI_THUMB) {
        const RECT t = ListThumb(&f);
        const int top = f.p.box.top + Px(8, f.p.dpi), room = f.p.box.bottom - Px(8, f.p.dpi) - top - (t.bottom - t.top);
        const int first = room > 0 ? (int)(Unit((float)(p.y - g.grabDelta.y), (float)top, (float)(top + room)) * (f.total - f.rows) + .5f) : 0;
        g.flyNew = g.flyNew || first != f.first;
        f.first = first;
        return;
    }
    const Item* it = PanelFind(&f.p, id);
    if (!it) return;
    const float knob = Px(20, f.p.dpi) * .5f;
    const float x = Unit(p.x + .5f, it->r.left + knob, it->r.right - knob);
    if (id == UI_WIDTH) {
        g.widthPx = SliderWidth(x);
    } else {
        if (id == UI_HUE) {
            f.hue = x * 359.9f;
        } else {
            f.sat = Unit(p.x + .5f, it->r.left + .5f, it->r.right - .5f);
            f.val = 1 - Unit(p.y + .5f, it->r.top + .5f, it->r.bottom - .5f);
        }
        TakeCustomColor();
    }
    if (Shape* sh = StyleTarget()) ApplyStyle(sh, id != UI_WIDTH, id == UI_WIDTH);
}

// ---- Tick: from the state to the screen ----

static void PlaceCapture(bool changed)
{
    Panel* p = &g.capture;
    int m = MonitorIndexAt(g.cursor);
    if (m < 0 || !g.win[m].shown || g.fly.p.up || (g.focusId && g.focusOn == ON_CAPTURE)) m = p->monitor;
    const bool want = g.ready && !g.hasSel && !g.pressed && m >= 0;
    if (want && m != p->monitor && p->alpha > 0) {   // it leaves the old monitor first
        p->up = false;
        return;
    }
    const bool came = want && !p->up;
    p->up = want;
    if (!want || (!changed && !came && m == p->monitor)) return;
    const MonitorFrame& f = g.frames[m];
    if (p->monitor != m) p->count = 0;
    p->monitor = m;
    p->dpi = f.dpi;
    CaptureBarBuild(p, g.ui, f.rc.right - f.rc.left - 2 * Px(8, f.dpi));
    PanelMove(p, (f.rc.left + f.rc.right - p->box.right) / 2, f.rc.top + Px(16, f.dpi));
    p->from = -Px(12, f.dpi);
    for (int i = 0; i < p->count; i++) {
        const Item& it = p->items[i];
        if (!it.on) continue;
        const float x = (it.r.left + it.r.right) * .5f - p->box.left;
        if (x != g.pillTo) {
            g.pillFrom = came ? x : p->pill;
            g.pillTo = x;
            g.pillT = came ? 1.f : 0.f;
        }
    }
}

static void PlaceBar(bool changed)
{
    Panel* p = &g.bar;
    const bool was = p->up, moving = (g.grab == GRAB_HANDLE || g.grab == GRAB_SELECTION) && !EqualRect(&g.sel, &g.fixedSel);
    p->up = g.ready && Finished() && !moving;
    if (!p->up) return;
    const bool moved = !was || !EqualRect(&g.barSel, &g.sel);
    if (!moved && !changed) return;
    if (moved) p->monitor = BarMonitor(g.sel, g.frames, g.count, g.cursor);
    const MonitorFrame& f = g.frames[p->monitor];
    const int left = p->box.left, edge = Px(8, f.dpi);
    p->dpi = f.dpi;
    EditBarBuild(p, g.ui, *g.s, f.rc.right - f.rc.left - 2 * edge);
    const SIZE size = { p->box.right, p->box.bottom };
    RECT box = BarBox(g.sel, size, f.rc, f.dpi, g.s->toolbarPosition, &g.side);
    // Its options come and go with the tool, but the tools stay where they are.
    if (!moved) box.left = Limit(left, f.rc.left + edge, f.rc.right - edge - size.cx);
    PanelMove(p, box.left, box.top);
    p->from = Px(12, f.dpi);
    g.barSel = g.sel;
}

static void PlaceFlyout(bool changed)
{
    Flyout& f = g.fly;
    Panel* p = &f.p;
    if (!p->up) return;
    const Panel* owner = g.bar.up ? &g.bar : &g.capture;
    const Item* opener = PanelFind(owner, f.opener);
    if (!owner->up || !opener) {
        CloseFlyout();
        return;
    }
    if (!changed && !g.flyNew) return;
    const MonitorFrame& m = g.frames[owner->monitor];
    const bool opens = !p->count;
    p->monitor = owner->monitor;
    p->dpi = m.dpi;
    const int gap = Px(8, m.dpi), edge = Px(8, m.dpi);
    const int below = m.rc.bottom - edge - owner->box.bottom - gap, above = owner->box.top - gap - m.rc.top - edge;
    f.room = opens ? (below > above ? below : above) : g.flyDown ? below : above;
    FlyoutBuild(&f, g.ui, *g.s, g.frames, g.count);
    if (opens && ListOpen()) {   // start at the current row
        wchar_t size[8];
        wsprintfW(size, L"%d", g.ui.text.size);
        const int row = ListFind(&f, f.kind == FLY_FONTS ? g.ui.text.face : size);
        f.first = row - f.rows / 2;
        FlyoutBuild(&f, g.ui, *g.s, g.frames, g.count);
    }
    const int w = p->box.right, h = p->box.bottom;
    if (opens) {
        const int most = f.kind == FLY_INK ? Px(300, m.dpi) : h;   // room for the custom color, which may come later
        g.flyDown = owner == &g.capture || g.side == 1;
        if (g.flyDown ? below < most && above > below : above < most && below > above) g.flyDown = !g.flyDown;
        p->from = g.flyDown ? -Px(8, m.dpi) : Px(8, m.dpi);
    }
    const int x = Limit(opener->r.left, m.rc.left + edge, m.rc.right - edge - w);
    const int y = g.flyDown ? owner->box.bottom + gap : owner->box.top - gap - h;
    PanelMove(p, x, Limit(y, m.rc.top + edge, m.rc.bottom - edge - h));
    g.flyNew = false;
}

static void PlaceLabel()
{
    Panel* p = &g.label;
    RECT r;
    p->up = g.ready && g.s->showDimensions && Highlight(&r);
    if (!p->up) return;
    int m = MonitorIndexAt(POINT{ r.left, r.top });
    if (m < 0) m = BarMonitor(r, g.frames, g.count, g.cursor);
    const MonitorFrame& f = g.frames[m];
    if (g.glideT < 1) r = g.view.rc;   // it travels with the highlight
    const RECT& full = g.glideT < 1 ? g.glideTo : r;
    static int w, h;
    if (p->dpi != f.dpi || w != full.right - full.left || h != full.bottom - full.top || !p->count) {
        const POINT at = { p->box.left, p->box.top };
        w = full.right - full.left;
        h = full.bottom - full.top;
        p->dpi = f.dpi;
        SizeBuild(p, w, h);
        PanelMove(p, at.x, at.y);
    }
    p->monitor = m;
    p->show = 1;   // it fades, but stays in its place
    const SIZE size = { p->box.right - p->box.left, p->box.bottom - p->box.top };
    const RECT box = LabelBox(r, size, f.rc, f.dpi, g.bar.up && g.side < 0);
    if (box.left != p->box.left || box.top != p->box.top) PanelMove(p, box.left, box.top);
}

static bool HasTip(const Item& it)
{
    return it.look != LOOK_ROW && it.look != LOOK_SPECTRUM && it.look != LOOK_HUE && it.look != LOOK_SLIDER;
}

static void PlaceTip()
{
    // The item under the pointer, or the one the keyboard is on.
    const int on = g.focusId ? g.focusOn : g.hotOn, id = g.focusId ? g.focusId : g.hotId;
    const Panel* q = PanelOf(on);
    const Item* it = q && id && !g.downId && q->up && (on == ON_FLYOUT || !g.fly.p.up) ? PanelFind(q, id) : nullptr;
    if (it && !HasTip(*it)) it = nullptr;
    Panel* p = &g.tip;
    if (!it) {
        p->up = false;
        g.tipOn = ON_NONE;
        g.tipId = 0;
        g.tipDue = 0;
        return;
    }
    if (on != g.tipOn || id != g.tipId) {   // the first one waits; along the bar they follow at once
        UINT wait = 400;
        SystemParametersInfoW(SPI_GETMOUSEHOVERTIME, 0, &wait, 0);
        g.tipDue = p->up || g.focusId ? g.now : g.now + wait;
        p->up = false;
        g.tipOn = on;
        g.tipId = id;
    }
    if (p->up || !g.tipDue || g.now < g.tipDue) return;
    const MonitorFrame& f = g.frames[q->monitor];
    p->up = true;
    p->monitor = q->monitor;
    p->dpi = f.dpi;
    p->show = 1;
    TipBuild(p, *it);
    const int w = p->box.right, h = p->box.bottom, gap = Px(8, f.dpi), edge = Px(4, f.dpi);
    const int below = q->box.bottom + gap, above = (on == ON_FLYOUT ? it->r.top : q->box.top) - gap - h;
    const bool down = on == ON_CAPTURE || (on == ON_EDIT && g.side == 1 && below + h + edge <= f.rc.bottom);
    PanelMove(p, Limit((it->r.left + it->r.right - w) / 2, f.rc.left + edge, f.rc.right - edge - w),
              Limit(down ? below : above, f.rc.top + edge, f.rc.bottom - edge - h));
}

// The keyboard focus follows when its item goes away.
static void KeepFocus()
{
    if (!g.focusId) return;
    const Panel* p = PanelOf(g.focusOn);
    if (p->up && PanelFind(p, g.focusId)) return;
    const int on = g.fly.p.up ? ON_FLYOUT : g.bar.up ? ON_EDIT : g.capture.up ? ON_CAPTURE : ON_NONE;
    int id = UI_NONE;
    if (const Panel* q = PanelOf(on)) {
        if (g.focusOn == ON_FLYOUT && PanelFind(q, g.fly.opener)) id = g.fly.opener;
        for (int i = 0; !id && i < q->count; i++)
            if (ItemFocusable(q->items[i])) id = q->items[i].id;
    }
    SetFocusItem(on, id);
}

void Targets()
{
    const UiState ui = Ui();
    const bool changed = memcmp(&ui, &g.ui, sizeof(ui)) != 0, copied = ui.copied && !g.ui.copied;
    g.ui = ui;

    RECT r = {};
    const bool shown = Highlight(&r);
    if (!shown) {
        g.glideT = 1;
        SetRectEmpty(&g.glideTo);
    } else if (!EqualRect(&r, &g.glideTo)) {   // only a highlight glides; a selection is under the pointer
        const bool glides = g_look.animations && g.view.shown && !g.hasSel && !g.dragging;
        g.glideFrom = g.view.rc;
        g.glideTo = r;
        g.glideT = glides ? 0.f : 1.f;
    }
    if (!Finished()) g.grip = g_look.animations ? 0.f : 1.f;
    if (!EqualRect(&g.sel, &g.seenSel)) {   // a blur reads only inside the selection, so its pixels change too
        for (int i = 0; i < g.doc.count; i++)
            if (g.doc.shapes[i].tool == TOOL_BLUR) DirtyRect(g.doc.shapes[i].bounds);
        g.seenSel = g.sel;
    }
    if (g.typed.text && g.now >= g.caretDue && GetCaretBlinkTime() != INFINITE) {
        g.caretOn = !g.caretOn;
        g.caretDue = g.now + GetCaretBlinkTime();
        DirtyRect(g.typed.caretRect(g.typed.caret), g.typedIndex < 0 ? g.doc.count : g.typedIndex);
    }

    PlaceCapture(changed);
    PlaceBar(changed);
    PlaceFlyout(changed);
    PlaceLabel();
    KeepFocus();
    const Item* it;
    g.hotOn = BarAt(g.cursor, &it);
    g.hotId = it && !it->off && !g.pressed && (g.grab == GRAB_NONE || g.grab == GRAB_ITEM) ? it->id : UI_NONE;
    if (g.downId && (g.hotOn != g.downOn || g.hotId != g.downId)) g.hotId = UI_NONE;   // nothing else lights up during a press
    PlaceTip();
    if (copied) Notify(EVENT_OBJECT_NAMECHANGE, ON_EDIT, UI_COPY);
}

// Moves v toward to; length ms is the way from 0 to 1. True while it is not there.
static bool Step(float* v, float to, float ms, float length)
{
    const float by = g_look.animations ? ms / length : 1;
    if (*v < to) *v = *v + by < to ? *v + by : to;
    else if (*v > to) *v = *v - by > to ? *v - by : to;
    return *v != to;
}

static bool Animate(float ms)
{
    bool more = false;
    for (int i = 0; i < g.count; i++) {
        OverlayWindow& w = g.win[i];
        if (!w.shown || w.fade == 1) continue;
        more |= Step(&w.fade, 1, ms, kMove);
        Opacity(&w, w.fade);
    }
    for (Panel* p : kPanels) {
        more |= Step(&p->alpha, p->up ? 1.f : 0.f, ms, kFade);
        if (p->up) more |= Step(&p->show, 1, ms, kMove);
        else if (p->alpha <= 0) p->show = 0;
    }
    for (int on = ON_CAPTURE; on <= ON_FLYOUT; on++) {
        Panel* p = PanelOf(on);
        for (int i = 0; p->alpha > 0 && i < p->count; i++) {
            Item& it = p->items[i];
            const float hot = it.hot, down = it.down;
            const bool over = it.id && on == g.hotOn && it.id == g.hotId;
            more |= Step(&it.hot, over || (g.grab == GRAB_ITEM && it.id == g.downId) ? 1.f : 0.f, ms, kFade);
            more |= Step(&it.down, over && it.id == g.downId ? 1.f : 0.f, ms, kFade);
            if (it.hot != hot || it.down != down) p->stale = true;
        }
    }
    more |= Step(&g.pillT, 1, ms, kMove);
    const float pill = g.pillFrom + (g.pillTo - g.pillFrom) * EaseMove(g.pillT);
    if (pill != g.capture.pill) {
        g.capture.pill = pill;
        g.capture.stale = true;
    }
    more |= Step(&g.glideT, 1, ms, kMove);
    if (Finished()) more |= Step(&g.grip, 1, ms, kMove);
    return more;
}

// ms: how much time passed for things that move. True while something still does.
bool Tick(float ms)
{
    if (g.done) return false;
    Targets();
    const bool more = Animate(ms);
    Refresh();
    return more;
}

// ms until something is due without input, INFINITE for nothing.
DWORD UntilDue()
{
    double due = 0;
    auto at = [&](double t) {
        if (t > 0 && (!due || t < due)) due = t;
    };
    if (!g.tip.up) at(g.tipDue);
    if (g.typed.text && GetCaretBlinkTime() != INFINITE) at(g.caretDue);
    if (g.now < g.copiedUntil) at(g.copiedUntil);
    return !due ? INFINITE : due <= g.now ? 0 : (DWORD)(due - g.now) + 1;
}

