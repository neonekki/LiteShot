#include "app/overlay/overlay_state.h"
class FramesSource : public PixelSource {
public:
    void Read(const RECT& r, DWORD* out) const override
    {
        int w = r.right - r.left;
        ZeroMemory(out, (SIZE_T)w * (r.bottom - r.top) * sizeof(DWORD));
        for (int i = 0; i < g.count; i++) {
            const MonitorFrame& f = g.frames[i];
            RECT part;
            if (!f.img.px || !IntersectRect(&part, &r, &f.rc)) continue;
            for (int y = part.top; y < part.bottom; y++)
                CopyMemory(out + (SIZE_T)(y - r.top) * w + (part.left - r.left),
                           f.img.px + (SIZE_T)(y - f.rc.top) * f.img.w + (part.left - f.rc.left),
                           (SIZE_T)(part.right - part.left) * sizeof(DWORD));
        }
    }
    RECT Bounds() const override { return g.sel; }
};
static FramesSource g_source;

OverlayState g;

// ---- what is where ----

Panel* PanelOf(int on)
{
    return on == ON_CAPTURE ? &g.capture : on == ON_EDIT ? &g.bar : on == ON_FLYOUT ? &g.fly.p : nullptr;
}

// The panel under p, and its item there or null.
int BarAt(POINT p, const Item** it)
{
    *it = nullptr;
    for (int on = ON_FLYOUT; on > ON_NONE; on--) {
        const Panel* q = PanelOf(on);
        if (!q->up || !PtInRect(&q->box, p)) continue;
        *it = PanelHit(q, p);
        return on;
    }
    return ON_NONE;
}

const Item* Focused()
{
    return g.focusId ? PanelFind(PanelOf(g.focusOn), g.focusId) : nullptr;
}

bool ListOpen()
{
    return g.fly.p.up && (g.fly.kind == FLY_FONTS || g.fly.kind == FLY_SIZES);
}

// The rectangle a click in Full screen mode would select: the monitor under p, or all.
RECT FullscreenTarget(POINT p)
{
    if (g.s->fullscreenDefaultTarget == FS_ALL) return g.bounds;
    int i = MonitorIndexAt(p);
    return g.frames[i < 0 ? 0 : i].rc;
}

// The rectangle shown undimmed: the selection, or what a click would select now.
bool Highlight(RECT* r)
{
    if (g.dragging || g.hasSel) {
        *r = g.sel;
        return !IsRectEmpty(r);
    }
    const Item* it;
    if (g.fly.p.up || (g.pick < 0 && BarAt(g.cursor, &it))) return false;
    if (g.mode == MODE_WINDOW) {
        int i = g.pick >= 0 ? g.pick : WindowsHitTest(g.windows, g.windowCount, g.cursor);
        if (i < 0) return false;
        *r = g.windows[i].rc;
        return true;
    }
    if (g.mode == MODE_FULLSCREEN) {
        *r = FullscreenTarget(g.cursor);
        return true;
    }
    return false;
}

// A finished selection: the edit bar, the handles and annotation apply.
bool Finished()
{
    return g.hasSel && !g.dragging;
}

// The 8 selection handles: corners and edge midpoints, clockwise from the top left.
POINT HandlePoint(const RECT& r, int i)
{
    int xs[3] = { r.left - 1, (r.left + r.right) / 2, r.right };
    int ys[3] = { r.top - 1, (r.top + r.bottom) / 2, r.bottom };
    static const int kx[8] = { 0, 1, 2, 2, 2, 1, 0, 0 }, ky[8] = { 0, 0, 0, 1, 2, 2, 2, 1 };
    return POINT{ xs[kx[i]], ys[ky[i]] };
}

// Selection handle under p, -1 if none. The whole border is grabbable: a band along each
// edge (10 px outside, 5 px inside, at 100% scaling) resizes that edge, and a larger box at
// each corner (12 px inside) resizes both. Corners win over edges. The inside part stays
// thin so drawing near the border still draws.
int SelHandleAt(POINT p)
{
    if (!Finished()) return -1;
    int dpi = (int)DpiAt(p);
    int out = MulDiv(10, dpi, 96), in = MulDiv(5, dpi, 96), corner = MulDiv(12, dpi, 96);
    const RECT& r = g.sel;
    // Small selections: the inside reach never passes the middle, so both edges stay reachable.
    int w = r.right - r.left, h = r.bottom - r.top;
    int inX = in < w / 3 ? in : w / 3, inY = in < h / 3 ? in : h / 3;
    int cX = corner < w / 3 ? corner : w / 3, cY = corner < h / 3 ? corner : h / 3;
    if (p.x < r.left - out || p.x >= r.right + out || p.y < r.top - out || p.y >= r.bottom + out) return -1;
    bool cl = p.x < r.left + cX, cr = p.x >= r.right - cX, ct = p.y < r.top + cY, cb = p.y >= r.bottom - cY;
    bool nearL = p.x < r.left + inX, nearR = p.x >= r.right - inX;
    bool nearT = p.y < r.top + inY, nearB = p.y >= r.bottom - inY;
    // A corner needs the point near both of its edges, within the larger corner reach.
    if ((nearL || nearT) && cl && ct) return 0;
    if ((nearR || nearT) && cr && ct) return 2;
    if ((nearR || nearB) && cr && cb) return 4;
    if ((nearL || nearB) && cl && cb) return 6;
    if (nearT) return 1;
    if (nearR) return 3;
    if (nearB) return 5;
    if (nearL) return 7;
    return -1;
}

int ShapeCorners(const RECT& r, POINT* out)   // clockwise from the top left
{
    out[0] = POINT{ r.left, r.top };
    out[1] = POINT{ r.right - 1, r.top };
    out[2] = POINT{ r.right - 1, r.bottom - 1 };
    out[3] = POINT{ r.left, r.bottom - 1 };
    return 4;
}

// What a shape's box and handles go around: its bounds hold room for its shadow too.
RECT ShapeBox(const Shape& sh)
{
    RECT r = sh.bounds;
    if (sh.tool != TOOL_BLUR) InflateRect(&r, -kShadowReach, -kShadowReach);
    return r;
}

// Pen strokes and texts have no handles of their own: the corners of their box scale them.
int ShapeHandles(const Shape* sh, POINT* out)
{
    const ITool* t = ToolById(sh->tool);
    const int n = t ? t->Handles(sh, out) : 0;
    return n ? n : ShapeCorners(ShapeBox(*sh), out);
}

int ShapeHandleAt(POINT p)
{
    if (g.picked < 0 || g.picked >= g.doc.count) return -1;
    POINT hp[kMaxHandles];
    int n = ShapeHandles(&g.doc.shapes[g.picked], hp);
    for (int i = 0; i < n; i++) {
        int d = Px(8, DpiAt(hp[i]));
        if (p.x >= hp[i].x - d && p.x <= hp[i].x + d && p.y >= hp[i].y - d && p.y <= hp[i].y + d) return i;
    }
    return -1;
}

int ShapeAt(POINT p) { return DocHitTest(&g.doc, p, Px(6, DpiAt(p))); }

// The placed text under p, -1 if none.
int TextAt(POINT p)
{
    for (int i = g.doc.count - 1; i >= 0; i--)
        if (g.doc.shapes[i].tool == TOOL_TEXT && ToolById(TOOL_TEXT)->HitTest(&g.doc.shapes[i], p, Px(4, DpiAt(p)))) return i;
    return -1;
}

// ---- painting ----

static int LineWidth(UINT dpi) { return dpi >= 144 ? 2 : 1; }

// The outer edges of the white frame on monitor m. The frame lies outside the selection; where the selection reaches the
// monitor's edge it lies inside, or nobody would see it. An edge on another monitor ends up outside of m.
static bool FrameBox(const View& v, const MonitorFrame& m, RECT* out)
{
    RECT t;
    if (!v.shown || !IntersectRect(&t, &v.rc, &m.rc)) return false;
    const int lw = LineWidth(m.dpi), away = 100;
    const RECT &r = v.rc, &k = m.rc;
    out->left = r.left < k.left ? k.left - away : r.left - lw > k.left ? r.left - lw : k.left + 1;
    out->top = r.top < k.top ? k.top - away : r.top - lw > k.top ? r.top - lw : k.top + 1;
    out->right = r.right > k.right ? k.right + away : r.right + lw < k.right ? r.right + lw : k.right - 1;
    out->bottom = r.bottom > k.bottom ? k.bottom + away : r.bottom + lw < k.bottom ? r.bottom + lw : k.bottom - 1;
    return true;
}

// The grips on monitor m, in the order of HandlePoint: two arms for a corner, one bar for a side. Empty where none is.
static void Grips(const View& v, const MonitorFrame& m, RECT (*out)[2])
{
    ZeroMemory(out, 8 * sizeof(out[0]));
    RECT o;
    if (!v.grips || !FrameBox(v, m, &o)) return;
    const int t = Px(3, m.dpi), grow = t - LineWidth(m.dpi);
    if (o.left > m.rc.left + grow) o.left -= grow;
    if (o.top > m.rc.top + grow) o.top -= grow;
    if (o.right < m.rc.right - grow) o.right += grow;
    if (o.bottom < m.rc.bottom - grow) o.bottom += grow;
    const int w = o.right - o.left, h = o.bottom - o.top, full = Px(20, m.dpi), third = (w < h ? w : h) / 3;
    const int arm = (int)((full < third ? full : third) * v.grip + .5f), half = (int)(Px(12, m.dpi) * v.grip + .5f);
    const int mx = (v.rc.left + v.rc.right) / 2, my = (v.rc.top + v.rc.bottom) / 2;
    if (arm < t) return;
    for (int i = 0; i < 4; i++) {
        const bool right = i == 1 || i == 2, low = i >= 2;
        const int x0 = right ? o.right - arm : o.left, y0 = low ? o.bottom - arm : o.top;
        const int x1 = right ? o.right - t : o.left, y1 = low ? o.bottom - t : o.top;
        out[2 * i][0] = RECT{ x0, y1, x0 + arm, y1 + t };
        out[2 * i][1] = RECT{ x1, y0, x1 + t, y0 + arm };
    }
    const int room = Px(96, m.dpi);
    if (w >= room) {
        out[1][0] = RECT{ mx - half, o.top, mx + half, o.top + t };
        out[5][0] = RECT{ mx - half, o.bottom - t, mx + half, o.bottom };
    }
    if (h >= room) {
        out[3][0] = RECT{ o.right - t, my - half, o.right, my + half };
        out[7][0] = RECT{ o.left, my - half, o.left + t, my + half };
    }
}

// A rectangle's outline, w px wide, inside r.
static void Outline(Canvas* c, const RECT& r, int w, DWORD rgb, int alpha)
{
    const RECT side[4] = { { r.left, r.top, r.right, r.top + w }, { r.left, r.bottom - w, r.right, r.bottom },
                           { r.left, r.top + w, r.left + w, r.bottom - w }, { r.right - w, r.top + w, r.right, r.bottom - w } };
    for (RECT s : side)
        if (IntersectRect(&s, &s, &c->clip)) {
            OffsetRect(&s, -c->ox, -c->oy);
            FillBox(c->px, c->stride, s, rgb, alpha);
        }
}

// White with a dark line around it: visible on every picture. Lite style tints the grips with the accent color.
static void DrawFrame(Canvas* c, const MonitorFrame& m)
{
    RECT o, t;
    if (!FrameBox(g.view, m, &o)) return;
    const int lw = LineWidth(m.dpi);
    const bool lite = g.s->style == STYLE_LITE;
    const DWORD gripColor = lite && !g_look.highContrast ? g_look.accent : 0xFFFFFF;
    Outline(c, o, lw, 0xFFFFFF, 255);
    InflateRect(&o, 1, 1);
    Outline(c, o, 1, 0x000000, 153);
    RECT grips[8][2];
    Grips(g.view, m, grips);
    for (const auto& k : grips) {
        UnionRect(&t, &k[0], &k[1]);
        InflateRect(&t, 2, 2);
        if (IsRectEmpty(&k[0]) || !IntersectRect(&t, &t, &c->clip)) continue;
        for (int pass = 0; pass < 2; pass++) {
            for (const RECT& r : k) {
                const float d = pass ? 0.f : 1.f;
                if (!IsRectEmpty(&r)) CanvasRoundRect(c, r.left - d, r.top - d, r.right + d, r.bottom + d, lw + (lite ? 1 : 0) + d);
            }
            CanvasFill(c, pass ? gripColor : 0x000000, pass ? 255 : 153);
        }
    }
}

static void DrawHandle(Canvas* c, POINT p)
{
    const float cx = p.x + 0.5f, cy = p.y + 0.5f, r = Px(12, DpiAt(p)) * 0.5f, line = DpiAt(p) / 96.f;
    CanvasDisc(c, cx, cy, r + line);
    CanvasFill(c, 0x000000, 90);
    CanvasDisc(c, cx, cy, r);
    CanvasFill(c, 0xFFFFFF);
    CanvasDisc(c, cx, cy, r - 2 * line);
    CanvasFill(c, g_look.accent);
}

static void DrawBox(Canvas* c, RECT r)
{
    InflateRect(&r, 1, 1);
    Outline(c, r, 1, 0xFFFFFF, 255);
    InflateRect(&r, 1, 1);
    Outline(c, r, 1, 0x000000, 128);
}

// The annotations inside the selection, the shape being made, the caret, and the box and handles of the picked shape.
static void DrawAnnotations(Canvas* band)
{
    Canvas c = *band;
    RECT t;
    if (CanvasClip(&c, g.view.rc)) {
        DrawShapes(g.doc.shapes, g.doc.count, &c);
        if (g.liveActive && IntersectRect(&t, &g.live.bounds, &c.clip)) DrawShapeOver(&g.live, g.doc.shapes, g.doc.count, &c);
        if (g.typed.text) {
            RECT lines[32];
            const int n = g.typed.selectionRects(lines, 32);
            for (int i = 0; i < n; i++) CanvasRoundRect(&c, (float)lines[i].left, (float)lines[i].top, (float)lines[i].right, (float)lines[i].bottom, 0);
            if (n) CanvasFill(&c, g_look.accent, 110);
            if (g.caretOn && !g.typed.selected()) {
                const RECT k = g.typed.caretRect(g.typed.caret);
                CanvasRoundRect(&c, (float)k.left, (float)k.top, (float)k.right, (float)k.bottom, 0);
                CanvasFill(&c, g.typed.text->color);
            }
        }
    }
    if (g.typed.text) DrawBox(band, ShapeBox(*g.typed.text));
    if (g.picked >= 0 && g.picked < g.doc.count) {
        const Shape* sh = &g.doc.shapes[g.picked];
        DrawBox(band, ShapeBox(*sh));
        POINT hp[kMaxHandles];
        int n = ShapeHandles(sh, hp);
        for (int i = 0; i < n; i++) DrawHandle(band, hp[i]);
    }
}

// The screen without the bars, for r inside monitor m and at most kBand rows, into the band: the frozen picture, dimmed
// outside the selection, and the annotations. c becomes the canvas on it.
static bool Compose(const MonitorFrame& m, const RECT& r, Canvas* c)
{
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w > g.bandW || h > kBand || !m.img.px) return false;
    RECT in;
    const bool lit = g.view.shown && IntersectRect(&in, &g.view.rc, &r);
    for (int y = r.top; y < r.bottom; y++) {
        const DWORD* src = m.img.px + (SIZE_T)(y - m.rc.top) * m.img.w + (r.left - m.rc.left);
        DWORD* dst = g.band + (SIZE_T)(y - r.top) * g.bandW;
        if (!lit || y < in.top || y >= in.bottom) {
            DimRow(dst, src, w, g.dim);
            continue;
        }
        const int a = in.left - r.left, b = in.right - r.left;
        DimRow(dst, src, a, g.dim);
        CopyMemory(dst + a, src + a, (SIZE_T)(b - a) * sizeof(DWORD));
        DimRow(dst + b, src + b, w - b, g.dim);
    }
    if (!CanvasInit(c, g.band, g.bandW, r.left, r.top, r, nullptr, g.mask, g.bandW * kBand)) return false;
    c->source = &g_source;
    if (g.view.shown) DrawAnnotations(c);
    return true;
}

// Reads what lies under a bar, for its acrylic.
static const DWORD* Scene(const RECT& r, int* stride)
{
    Canvas c;
    if (!Compose(*g.scene, r, &c)) return nullptr;
    *stride = g.bandW;
    return g.band;
}

Panel* const kPanels[5] = { &g.label, &g.capture, &g.bar, &g.fly.p, &g.tip };   // the topmost last

static int Alpha256(const Panel* p) { return (int)(p->alpha * 256 + .5f); }
static int Shift(const Panel* p) { return (int)floorf(p->from * (1 - EaseEnter(p->show)) + .5f); }

// r in virtual-screen pixels, on w's monitor.
void PaintRect(const OverlayWindow* w, HDC dc, const RECT& r)
{
    const MonitorFrame& m = *w->frame;
    for (int top = r.top; top < r.bottom; top += kBand) {
        const RECT b = { r.left, top, r.right, top + kBand < r.bottom ? top + kBand : r.bottom };
        Canvas c;
        if (!Compose(m, b, &c)) return;
        DrawFrame(&c, m);
        for (const Panel* p : kPanels)
            if (p->monitor == w - g.win) LayerBlend(&p->layer, g.band, g.bandW, b, Alpha256(p), Shift(p));
        BitBlt(dc, b.left - m.rc.left, b.top - m.rc.top, b.right - b.left, b.bottom - b.top, g.bandDC, 0, 0, SRCCOPY);
    }
}

// Draws the bars whose picture is out of date.
void PaintPanels(int monitor)
{
    for (Panel* p : kPanels) {
        if (p->monitor != monitor || p->alpha <= 0) continue;
        const bool bar = p != &g.tip && p != &g.label;
        const int focus = g.focusId && p == PanelOf(g.focusOn) ? g.focusId : UI_NONE;
        g.scene = &g.frames[monitor];
        PanelDraw(p, bar ? &g.ui : nullptr, *g.s, p == &g.fly.p ? &g.fly : nullptr, focus, g.s->barStyle == BAR_BLUR,
                  g.frames[monitor].rc, Scene);
    }
}

void Paint(OverlayWindow* w)
{
    if (g.done || !w->frame->img.px) {   // after Finish the frames may be freed
        ValidateRect(w->hwnd, nullptr);
        return;
    }
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    PaintPanels((int)(w - g.win));
    // Compose each invalid rectangle on its own: a moving selection edge invalidates thin
    // strips, and their bounding box could be most of the screen.
    if (!g.rgnPaint) g.rgnPaint = CreateRectRgn(0, 0, 0, 0);
    int kind = GetUpdateRgn(w->hwnd, g.rgnPaint, FALSE);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w->hwnd, &ps);
    alignas(8) BYTE stack[sizeof(RGNDATAHEADER) + 256 * sizeof(RECT)];
    RGNDATA* rd = (RGNDATA*)stack;
    DWORD need = kind > NULLREGION ? GetRegionData(g.rgnPaint, 0, nullptr) : 0;
    const RECT* list = &ps.rcPaint;
    DWORD n = 1;
    if (need && need <= sizeof(stack) && GetRegionData(g.rgnPaint, need, rd)) {
        list = (const RECT*)rd->Buffer;
        n = rd->rdh.nCount;
    }
    for (DWORD i = 0; i < n; i++) {
        RECT r = list[i];
        OffsetRect(&r, w->frame->rc.left, w->frame->rc.top);
        if (IntersectRect(&r, &r, &w->frame->rc)) PaintRect(w, dc, r);
    }
    EndPaint(w->hwnd, &ps);
    if (!g.ready) return;
    QueryPerformanceCounter(&t1);
    long long d = t1.QuadPart - t0.QuadPart;
    g.paints++;
    g.paintTicks += d;
    if (d > g.paintMaxTicks) g.paintMaxTicks = d;
    if (g.dragPaints++ && g.now - g.dragLast > g.dragGap) g.dragGap = g.now - g.dragLast;
    g.dragLast = g.now;
}

// ---- repainting only what changed ----

void Invalidate(const RECT& r)
{
    for (int i = 0; i < g.count; i++) {
        RECT t;
        if (!g.win[i].shown || !IntersectRect(&t, &r, &g.frames[i].rc)) continue;
        OffsetRect(&t, -g.frames[i].rc.left, -g.frames[i].rc.top);
        OverlayInvalidateRect(g.win[i].hwnd, &t, FALSE);
    }
}

// The area between two highlights, the frame lines that moved, and the grips that did.
static void InvalidateView(const View& a, const View& b)
{
    if (!g.rgnAll) g.rgnAll = CreateRectRgn(0, 0, 0, 0);
    if (!g.rgnTmp) g.rgnTmp = CreateRectRgn(0, 0, 0, 0);
    HRGN all = g.rgnAll, t = g.rgnTmp;
    for (int i = 0; i < g.count; i++) {
        const MonitorFrame& m = g.frames[i];
        if (!g.win[i].shown) continue;
        RECT ra, rb;
        const bool ha = FrameBox(a, m, &ra), hb = FrameBox(b, m, &rb);
        if (!ha && !hb) continue;
        const int k = LineWidth(m.dpi) + 3;
        if (!ha) ra = rb;
        if (!hb) rb = ra;
        if (ha != hb) {
            Invalidate(RECT{ ra.left - k, ra.top - k, ra.right + k, ra.bottom + k });
        } else if (!EqualRect(&a.rc, &b.rc)) {
            SetRectRgn(all, a.rc.left - k, a.rc.top - k, a.rc.right + k, a.rc.bottom + k);
            SetRectRgn(t, b.rc.left - k, b.rc.top - k, b.rc.right + k, b.rc.bottom + k);
            CombineRgn(all, all, t, RGN_XOR);
            SetRectRgn(t, m.rc.left, m.rc.top, m.rc.right, m.rc.bottom);
            CombineRgn(all, all, t, RGN_AND);
            OffsetRgn(all, -m.rc.left, -m.rc.top);
            OverlayInvalidateRgn(g.win[i].hwnd, all, FALSE);
            for (const RECT& r : { ra, rb }) {
                if (a.rc.left != b.rc.left) Invalidate(RECT{ r.left - k, r.top - k, r.left + k, r.bottom + k });
                if (a.rc.right != b.rc.right) Invalidate(RECT{ r.right - k, r.top - k, r.right + k, r.bottom + k });
                if (a.rc.top != b.rc.top) Invalidate(RECT{ r.left - k, r.top - k, r.right + k, r.top + k });
                if (a.rc.bottom != b.rc.bottom) Invalidate(RECT{ r.left - k, r.bottom - k, r.right + k, r.bottom + k });
            }
        }
        RECT ga[8][2], gb[8][2];
        Grips(a, m, ga);
        Grips(b, m, gb);
        for (int j = 0; j < 8; j++) {
            if (!memcmp(ga[j], gb[j], sizeof(ga[j]))) continue;
            for (const auto* set : { &ga[j], &gb[j] }) {
                RECT r;
                UnionRect(&r, &(*set)[0], &(*set)[1]);
                InflateRect(&r, 2, 2);
                Invalidate(r);
            }
        }
    }
}

// A panel's acrylic shows the screen around it too.
static RECT Reach(const Panel* p)
{
    RECT r = p->box;
    InflateRect(&r, Px(80, p->dpi), Px(80, p->dpi));
    return r;
}

static void RefreshPanel(Panel* p)
{
    const int a = Alpha256(p);
    RECT now = {};
    if (a > 0) {
        now = LayerFull(p->box, p->dpi);
        OffsetRect(&now, 0, Shift(p));
    }
    if (a == p->drawnAlpha && EqualRect(&now, &p->drawn) && !(a > 0 && (p->stale || p->stalePlate))) return;
    if (!IsRectEmpty(&p->drawn)) Invalidate(p->drawn);
    if (a > 0) Invalidate(now);
    p->drawn = now;
    p->drawnAlpha = a;
}

void Refresh()
{
    View v = {};
    v.shown = Highlight(&v.rc);
    v.grips = Finished();
    v.grip = v.grips ? EaseEnter(g.grip) : 0;
    if (v.shown && g.glideT < 1) {
        const float t = EaseMove(g.glideT);
        const LONG *a = &g.glideFrom.left, *b = &g.glideTo.left;
        for (int i = 0; i < 4; i++) (&v.rc.left)[i] = a[i] + (LONG)floorf((b[i] - a[i]) * t + .5f);
    }
    if (!v.shown) SetRectEmpty(&v.rc);
    RECT a, b;
    for (Panel* p : { &g.capture, &g.bar, &g.fly.p }) {
        if (p->alpha <= 0) continue;
        const RECT reach = Reach(p);
        IntersectRect(&a, &g.view.rc, &reach);
        IntersectRect(&b, &v.rc, &reach);
        if (!EqualRect(&a, &b) || (IntersectRect(&a, &g.dirty, &v.rc) && IntersectRect(&a, &a, &reach))) p->stalePlate = true;
    }
    if (memcmp(&v, &g.view, sizeof(v))) InvalidateView(g.view, v);
    g.view = v;
    if (!IsRectEmpty(&g.dirty)) Invalidate(g.dirty);
    SetRectEmpty(&g.dirty);
    for (Panel* p : kPanels) RefreshPanel(p);
}

