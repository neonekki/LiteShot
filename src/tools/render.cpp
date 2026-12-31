#include "tools/render.h"
#include "tools/effect.h"

namespace {

// FNV-1a, 64 bit.
unsigned long long Mix(unsigned long long h, const void* p, SIZE_T n)
{
    const BYTE* b = (const BYTE*)p;
    for (SIZE_T i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ULL;
    return h;
}

// What a blur reads: the screen from base with shapes[0..count) drawn over it.
class LayeredSource : public PixelSource {
public:
    const PixelSource* base;
    const Shape* shapes;
    int count;
    RECT area;
    unsigned long long rev;
    mutable bool failed = false;

    // a: the blur's bounds. The shapes are drawn only there. The revision covers those that touch it, and through a
    // blur below also those that touch that one, and how the selection cuts it.
    LayeredSource(const PixelSource* b, const Shape* s, int n, const RECT& a) : base(b), shapes(s), count(n), area(a)
    {
        unsigned long long h = 14695981039346656037ULL;
        unsigned long long br = base->Revision();
        h = Mix(h, &base, sizeof(base));
        h = Mix(h, &br, sizeof(br));
        h = Mix(h, &count, sizeof(count));
        RECT reach = area;
        for (int i = count - 1; i >= 0; i--) {
            const Shape& sh = shapes[i];
            RECT t;
            if (!IntersectRect(&t, &sh.bounds, &reach)) continue;
            if (sh.tool == TOOL_BLUR) {
                UnionRect(&reach, &reach, &sh.bounds);
                t = base->Bounds();
                h = Mix(h, &t, sizeof(t));
            }
            h = Mix(h, &i, sizeof(i));
            h = Mix(h, &sh.tool, sizeof(sh.tool));
            h = Mix(h, &sh.color, sizeof(sh.color));
            h = Mix(h, &sh.width, sizeof(sh.width));
            h = Mix(h, &sh.fontPx, sizeof(sh.fontPx));
            h = Mix(h, sh.face, sizeof(sh.face));
            h = Mix(h, &sh.bold, sizeof(sh.bold));
            h = Mix(h, &sh.italic, sizeof(sh.italic));
            h = Mix(h, &sh.underline, sizeof(sh.underline));
            h = Mix(h, &sh.filled, sizeof(sh.filled));
            h = Mix(h, &sh.effect, sizeof(sh.effect));
            h = Mix(h, &sh.count, sizeof(sh.count));
            if (sh.pts) h = Mix(h, sh.pts, (SIZE_T)sh.count * sizeof(POINT));
            h = Mix(h, &sh.len, sizeof(sh.len));
            if (sh.text) h = Mix(h, sh.text, (SIZE_T)sh.len * sizeof(wchar_t));
        }
        rev = h ? h : 1;
    }

    void Read(const RECT& r, DWORD* out) const override
    {
        base->Read(r, out);
        bool any = false;
        RECT t, in;
        if (!IntersectRect(&in, &r, &area)) return;
        for (int i = 0; i < count && !any; i++) any = IntersectRect(&t, &shapes[i].bounds, &in) != FALSE;
        if (!any) return;
        const int w = r.right - r.left;
        const SIZE_T n = (SIZE_T)w * (r.bottom - r.top);
        BYTE* mask = n <= 0x7FFFFFFF ? (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n) : nullptr;
        Canvas c;
        bool drawn = mask && CanvasInit(&c, out, w, r.left, r.top, r, nullptr, mask, (int)n) && CanvasClip(&c, in);
        if (drawn) {
            c.source = base;
            DrawShapes(shapes, count, &c);
            drawn = !c.failed;
        }
        failed = failed || !drawn;
        if (mask) HeapFree(GetProcessHeap(), 0, mask);
    }

    RECT Bounds() const override { return base->Bounds(); }
    unsigned long long Revision() const override { return rev; }
    const void* Identity() const override { return base->Identity(); }
    bool Failed() const override { return failed || base->Failed(); }
};

}   // namespace

void DrawShapeOver(const Shape* s, const Shape* below, int count, Canvas* c)
{
    const ITool* tool = ToolById(s->tool);
    if (!tool) {
        c->failed = true;
        return;
    }
    if (s->tool != TOOL_BLUR || !c->source || count <= 0) {
        tool->Draw(s, c);
        return;
    }
    LayeredSource src(c->source, below, count, s->bounds);
    const PixelSource* keep = c->source;
    c->source = &src;
    tool->Draw(s, c);
    c->source = keep;
}

void DrawShapes(const Shape* shapes, int count, Canvas* c)
{
    RECT t;
    for (int i = 0; i < count; i++)
        if (IntersectRect(&t, &shapes[i].bounds, &c->clip)) DrawShapeOver(&shapes[i], shapes, i, c);
}

// The image before any annotation is drawn, for the blur tool: a copy of the part under
// blur shapes, because the image itself changes band by band while shapes are drawn.
// DrawShapes adds the shapes under each blur on top of it.
class CopySource : public PixelSource {
public:
    RECT image;          // the whole image, virtual-screen pixels
    RECT rc;             // the copied part
    DWORD* px;
    void Read(const RECT& r, DWORD* out) const override
    {
        int w = r.right - r.left;
        ZeroMemory(out, (SIZE_T)w * (r.bottom - r.top) * sizeof(DWORD));
        RECT part;
        if (!px || !IntersectRect(&part, &r, &rc)) return;
        int cw = rc.right - rc.left;
        for (int y = part.top; y < part.bottom; y++)
            CopyMemory(out + (SIZE_T)(y - r.top) * w + (part.left - r.left),
                       px + (SIZE_T)(y - rc.top) * cw + (part.left - rc.left),
                       (SIZE_T)(part.right - part.left) * sizeof(DWORD));
    }
    RECT Bounds() const override { return image; }
};

static const int kRows = 256;

bool RenderShapes(const Shape* shapes, int count, Image* img, POINT origin)
{
    if (count <= 0) return true;
    int w = img->w;
    const int maskCap = w * kRows;
    BYTE* mask = (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, maskCap);
    if (!mask) return false;

    CopySource src = {};
    SetRect(&src.image, origin.x, origin.y, origin.x + w, origin.y + img->h);
    for (int i = 0; i < count; i++) {
        RECT t;
        if (shapes[i].tool != TOOL_BLUR || !IntersectRect(&t, &shapes[i].bounds, &src.image)) continue;
        InflateRect(&t, kMosaicMargin, kMosaicMargin);
        IntersectRect(&t, &t, &src.image);
        UnionRect(&src.rc, &src.rc, &t);
    }
    bool ok = true;
    if (!IsRectEmpty(&src.rc)) {
        int cw = src.rc.right - src.rc.left, ch = src.rc.bottom - src.rc.top;
        src.px = (DWORD*)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)cw * ch * sizeof(DWORD));
        if (src.px) {
            for (int y = 0; y < ch; y++)
                CopyMemory(src.px + (SIZE_T)y * cw,
                           img->px + (SIZE_T)(src.rc.top - origin.y + y) * w + (src.rc.left - origin.x),
                           (SIZE_T)cw * sizeof(DWORD));
        } else {
            ok = false;
        }
    }
    for (int top = 0; ok && top < img->h; top += kRows) {
        int rows = img->h - top < kRows ? img->h - top : kRows;
        RECT clip = { origin.x, origin.y + top, origin.x + w, origin.y + top + rows };
        bool any = false;
        for (int i = 0; i < count && !any; i++) {
            RECT t;
            any = IntersectRect(&t, &shapes[i].bounds, &clip) != FALSE;
        }
        if (!any) continue;
        Canvas c;
        ok = CanvasInit(&c, img->px + (SIZE_T)top * w, w, clip.left, clip.top, clip, nullptr, mask, maskCap);
        if (!ok) break;
        c.source = src.px ? &src : nullptr;
        DrawShapes(shapes, count, &c);
        ok = !c.failed;
    }
    HeapFree(GetProcessHeap(), 0, mask);
    if (src.px) HeapFree(GetProcessHeap(), 0, src.px);
    EffectReset();
    return ok;
}
