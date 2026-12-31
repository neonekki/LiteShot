// Arrow: drag from tail to head. The shaft grows from a thin tail to its full width at a swept-back head with rounded
// corners. A short arrow is the same shape, only smaller.
#include "tools/tool.h"
#include <math.h>

struct ArrowGeo {
    float tx, ty, hx, hy;     // tail and tip, pixel centers
    float bx, by;             // where the shaft meets the head
    float width;              // of the shaft at the head
    float head[8];            // tip, one barb, the notch between them, the other barb
};

static ArrowGeo Geometry(const Shape* s)
{
    ArrowGeo g;
    g.tx = s->pts[0].x + 0.5f;
    g.ty = s->pts[0].y + 0.5f;
    g.hx = s->pts[1].x + 0.5f;
    g.hy = s->pts[1].y + 0.5f;
    float dx = g.hx - g.tx, dy = g.hy - g.ty, len = sqrtf(dx * dx + dy * dy);
    float L = fmaxf(s->width * 4.0f, 14.0f);   // head length
    const float fit = fminf(len / (L * 1.6f), 1.0f);
    L *= fit;
    g.width = s->width * fit;
    float ux = len > 0 ? dx / len : 1.0f, uy = len > 0 ? dy / len : 0.0f;
    const float half = L * 0.46f, notch = L * 0.8f;
    const float baseX = g.hx - ux * L, baseY = g.hy - uy * L;
    g.bx = g.hx - ux * notch;
    g.by = g.hy - uy * notch;
    const float head[8] = { g.hx, g.hy, baseX - uy * half, baseY + ux * half, g.bx, g.by, baseX + uy * half, baseY - ux * half };
    CopyMemory(g.head, head, sizeof(head));
    return g;
}

class ArrowTool : public ITool {
public:
    int Id() const override { return TOOL_ARROW; }
    const wchar_t* Name() const override { return L"Arrow"; }
    wchar_t Key() const override { return L'A'; }

    void Begin(Shape* s, POINT p) const override
    {
        ShapeAddPoint(s, p);
        ShapeAddPoint(s, p);
    }

    void Drag(Shape* s, POINT p) const override { s->pts[1] = p; }

    bool End(Shape* s) const override
    {
        int dx = s->pts[1].x - s->pts[0].x, dy = s->pts[1].y - s->pts[0].y;
        return dx * dx + dy * dy >= 9;
    }

    void Draw(const Shape* s, Canvas* c) const override
    {
        const ArrowGeo g = Geometry(s);
        CanvasInk(c, s->color, (float)s->width, [&] {
            CanvasTaper(c, g.tx, g.ty, g.bx, g.by, g.width * 0.225f, g.width * 0.5f);
            CanvasPolygon(c, g.head, 4, g.width * 0.35f);
        });
    }

    RECT Bounds(const Shape* s) const override
    {
        int pad = s->width * 2 + 8 + kShadowReach;
        return InflatedBox(s->pts, 2, pad);
    }

    bool HitTest(const Shape* s, POINT p, int tol) const override
    {
        ArrowGeo g = Geometry(s);
        float x = p.x + 0.5f, y = p.y + 0.5f;
        if (DistToSegment(x, y, g.tx, g.ty, g.hx, g.hy) <= s->width * 0.5f + tol) return true;
        float cx = (g.head[0] + g.head[2] + g.head[6]) / 3.0f, cy = (g.head[1] + g.head[3] + g.head[7]) / 3.0f;
        float dx = x - cx, dy = y - cy;
        float r = s->width * 1.5f + 4.0f + tol;
        return dx * dx + dy * dy <= r * r;
    }

    int Handles(const Shape* s, POINT* out) const override
    {
        out[0] = s->pts[0];
        out[1] = s->pts[1];
        return 2;
    }

    void MoveHandle(Shape* s, int h, POINT p) const override { s->pts[h] = p; }
};

static const ArrowTool kArrow;
extern const ITool* const kArrowTool = &kArrow;
