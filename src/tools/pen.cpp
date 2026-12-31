// Pen: a freehand stroke with round caps, a smooth curve while it is drawn already.
#include "tools/tool.h"
#include <math.h>

static int Spacing(const Shape* s) { return s->width / 2 > 3 ? s->width / 2 : 3; }

RECT PenTail(const Shape* s)
{
    const int n = s->count < 3 ? s->count : 3;   // the curve before them does not depend on the last point
    return InflatedBox(s->pts + s->count - n, n, s->width / 2 + 2 + kShadowReach + Spacing(s));
}

// A quadratic curve as short straight pieces.
static void Curve(Canvas* c, float x0, float y0, float cx, float cy, float x1, float y1, float hw)
{
    const float pad = hw + 1.0f + c->soft + c->drop;
    if (fminf(fminf(x0, x1), cx) - pad >= c->clip.right || fmaxf(fmaxf(x0, x1), cx) + pad <= c->clip.left ||
        fminf(fminf(y0, y1), cy) - pad >= c->clip.bottom || fmaxf(fmaxf(y0, y1), cy) + pad <= c->clip.top) return;
    // How far the curve bulges from a straight line decides how many pieces nobody can see.
    const float bulge = hypotf(x0 - 2 * cx + x1, y0 - 2 * cy + y1) * 0.25f;
    const int n = (int)fminf(1.0f + 2.0f * sqrtf(bulge), 24.0f);
    float px = x0, py = y0;
    for (int i = 1; i <= n; i++) {
        const float t = (float)i / n, u = 1.0f - t;
        const float x = u * u * x0 + 2 * u * t * cx + t * t * x1, y = u * u * y0 + 2 * u * t * cy + t * t * y1;
        CanvasSegment(c, px, py, x, y, hw);
        px = x;
        py = y;
    }
}

class PenTool : public ITool {
public:
    int Id() const override { return TOOL_PEN; }
    const wchar_t* Name() const override { return L"Pen"; }
    wchar_t Key() const override { return L'P'; }

    void Begin(Shape* s, POINT p) const override { ShapeAddPoint(s, p); }

    void Drag(Shape* s, POINT p) const override
    {
        // Points closer than this follow the shaking hand, not the stroke. The last one always stays under the pointer.
        const int n = s->count, gap = Spacing(s);
        if (n > 1) {
            const int dx = s->pts[n - 1].x - s->pts[n - 2].x, dy = s->pts[n - 1].y - s->pts[n - 2].y;
            if (dx * dx + dy * dy < gap * gap) {
                s->pts[n - 1] = p;
                return;
            }
        }
        if (s->pts[n - 1].x != p.x || s->pts[n - 1].y != p.y) ShapeAddPoint(s, p);
    }

    bool End(Shape* s) const override { return s->count > 0; }   // nothing moves at the release

    void Draw(const Shape* s, Canvas* c) const override
    {
        CanvasInk(c, s->color, (float)s->width, [&] {
            const float hw = s->width * 0.5f;
            // Curves from the middle of one piece to the middle of the next, with the point between them as the control
            // point: smooth at every joint, and a new point changes only the end of the stroke.
            float x = s->pts[0].x + 0.5f, y = s->pts[0].y + 0.5f;
            for (int i = 1; i < s->count - 1; i++) {
                const float cx = s->pts[i].x + 0.5f, cy = s->pts[i].y + 0.5f;
                const float ex = (cx + s->pts[i + 1].x + 0.5f) * 0.5f, ey = (cy + s->pts[i + 1].y + 0.5f) * 0.5f;
                Curve(c, x, y, cx, cy, ex, ey, hw);
                x = ex;
                y = ey;
            }
            const POINT& last = s->pts[s->count - 1];
            CanvasSegment(c, x, y, last.x + 0.5f, last.y + 0.5f, hw);
        });
    }

    RECT Bounds(const Shape* s) const override { return InflatedBox(s->pts, s->count, s->width / 2 + 2 + kShadowReach); }

    bool HitTest(const Shape* s, POINT p, int tol) const override
    {
        float limit = s->width * 0.5f + tol;
        for (int i = 0; i < s->count; i++) {
            const POINT& a = s->pts[i > 0 ? i - 1 : 0];
            const POINT& b = s->pts[i];
            if (DistToSegment((float)p.x, (float)p.y, (float)a.x, (float)a.y, (float)b.x, (float)b.y) <= limit)
                return true;
        }
        return false;
    }
};

static const PenTool kPen;
extern const ITool* const kPenTool = &kPen;
