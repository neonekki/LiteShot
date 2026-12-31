// Rectangle: drag from corner to corner. Outline by default, filled with rectangle_filled.
#include "tools/tool.h"

static const float kCorner = 4.0f;   // radius of the inner edge

static RECT Box(const Shape* s)   // inclusive corners as a right/bottom exclusive rectangle
{
    POINT a = s->pts[0], b = s->pts[s->count > 1 ? 1 : 0];
    RECT r = { a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, (a.x > b.x ? a.x : b.x) + 1,
               (a.y > b.y ? a.y : b.y) + 1 };
    return r;
}

class RectTool : public ITool {
public:
    int Id() const override { return TOOL_RECTANGLE; }
    const wchar_t* Name() const override { return L"Rectangle"; }
    wchar_t Key() const override { return L'B'; }

    void Begin(Shape* s, POINT p) const override
    {
        ShapeAddPoint(s, p);
        ShapeAddPoint(s, p);
    }

    void Drag(Shape* s, POINT p) const override { s->pts[1] = p; }

    bool End(Shape* s) const override
    {
        return s->count == 2 && s->pts[0].x != s->pts[1].x && s->pts[0].y != s->pts[1].y;
    }

    void Draw(const Shape* s, Canvas* c) const override
    {
        const RECT r = Box(s);
        const float hw = s->width * 0.5f;
        CanvasInk(c, s->color, (float)s->width, [&] {
            if (s->filled)
                CanvasRoundRect(c, (float)r.left, (float)r.top, (float)r.right, (float)r.bottom, kCorner);
            else   // centered on the outer pixel rows, so the stroke grows both ways from the drag
                CanvasRoundRectStroke(c, r.left + 0.5f - hw, r.top + 0.5f - hw, r.right - 0.5f + hw, r.bottom - 0.5f + hw,
                                      kCorner + hw, (float)s->width);
        });
    }

    RECT Bounds(const Shape* s) const override
    {
        RECT r = Box(s);
        int pad = s->width / 2 + 2 + kShadowReach;
        InflateRect(&r, pad, pad);
        return r;
    }

    bool HitTest(const Shape* s, POINT p, int tol) const override
    {
        RECT r = Box(s);
        float hw = s->width * 0.5f + tol;
        if (s->filled) {
            InflateRect(&r, tol, tol);
            return PtInRect(&r, p) != FALSE;
        }
        float l = (float)r.left, t = (float)r.top, rr = (float)r.right - 1, b = (float)r.bottom - 1;
        float x = (float)p.x, y = (float)p.y;
        return DistToSegment(x, y, l, t, rr, t) <= hw || DistToSegment(x, y, rr, t, rr, b) <= hw ||
               DistToSegment(x, y, rr, b, l, b) <= hw || DistToSegment(x, y, l, b, l, t) <= hw;
    }

    // Handles: the four corners, clockwise from the top left.
    int Handles(const Shape* s, POINT* out) const override
    {
        RECT r = Box(s);
        out[0] = POINT{ r.left, r.top };
        out[1] = POINT{ r.right - 1, r.top };
        out[2] = POINT{ r.right - 1, r.bottom - 1 };
        out[3] = POINT{ r.left, r.bottom - 1 };
        return 4;
    }

    void MoveHandle(Shape* s, int h, POINT p) const override
    {
        RECT r = Box(s);
        POINT opposite[4] = { { r.right - 1, r.bottom - 1 }, { r.left, r.bottom - 1 }, { r.left, r.top },
                              { r.right - 1, r.top } };
        s->pts[0] = opposite[h];
        s->pts[1] = p;
    }
};

static const RectTool kRect;
extern const ITool* const kRectTool = &kRect;
