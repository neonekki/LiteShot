#include "tools/canvas.h"
#include <math.h>

static inline float Clamp01(float v)
{
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

static inline float Minf(float a, float b) { return a < b ? a : b; }
static inline float Maxf(float a, float b) { return a > b ? a : b; }

bool CanvasInit(Canvas* c, DWORD* px, int stride, int ox, int oy, RECT clip, HDC dc, BYTE* mask, int maskCap)
{
    ZeroMemory(c, sizeof(*c));
    int w = clip.right - clip.left, h = clip.bottom - clip.top;
    if (w <= 0 || h <= 0 || (long long)w * h > maskCap) return false;
    c->px = px;
    c->stride = stride;
    c->ox = ox;
    c->oy = oy;
    c->clip = clip;
    c->dc = dc;
    c->mask = mask;
    c->maskX = clip.left;
    c->maskY = clip.top;
    c->maskW = w;
    SetRectEmpty(&c->used);
    return true;
}

bool CanvasClip(Canvas* c, const RECT& r)
{
    return IntersectRect(&c->clip, &c->clip, &r) != FALSE;
}

// The pixel range of a float box, clipped. Returns false when empty.
static bool Range(Canvas* c, float l, float t, float r, float b, RECT* out)
{
    RECT box = { (LONG)floorf(l), (LONG)floorf(t), (LONG)ceilf(r), (LONG)ceilf(b) };
    if (!IntersectRect(out, &box, &c->clip)) return false;
    UnionRect(&c->used, &c->used, out);
    return true;
}

static inline void Put(Canvas* c, int x, int y, float cov)
{
    BYTE v = (BYTE)(cov * 255.0f + 0.5f);
    BYTE* m = &c->mask[(y - c->maskY) * c->maskW + (x - c->maskX)];
    if (v > *m) *m = v;
}

// Coverage of a pixel whose center is sd outside the edge (inside: negative).
static inline float Edge(const Canvas* c, float sd)
{
    if (c->soft <= 0.0f) return Clamp01(0.5f - sd);
    const float t = Clamp01(0.5f - sd / (2.0f * c->soft));
    return t * t * (3.0f - 2.0f * t);
}

void CanvasSegment(Canvas* c, float x0, float y0, float x1, float y1, float hw)
{
    CanvasTaper(c, x0, y0, x1, y1, hw, hw);
}

void CanvasTaper(Canvas* c, float x0, float y0, float x1, float y1, float hw0, float hw1)
{
    y0 += c->drop;
    y1 += c->drop;
    float pad = Maxf(hw0, hw1) + 1.0f + c->soft;
    RECT r;
    if (!Range(c, Minf(x0, x1) - pad, Minf(y0, y1) - pad, Maxf(x0, x1) + pad, Maxf(y0, y1) + pad, &r)) return;
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    float inv = len2 > 0.0f ? 1.0f / len2 : 0.0f;
    bool narrow = fabsf(dy) > 0.01f;
    float reach = narrow ? pad * sqrtf(len2) / fabsf(dy) + 1.0f : 0.0f;
    for (int y = r.top; y < r.bottom; y++) {
        float py = y + 0.5f - y0;
        // Only the pixels near the endless line through both ends can be covered.
        int xl = r.left, xr = r.right;
        if (narrow) {
            float mid = x0 + py * dx / dy;
            xl = (int)Minf(Maxf(floorf(mid - reach), (float)xl), (float)xr);
            xr = (int)Maxf(Minf(ceilf(mid + reach), (float)xr), (float)xl);
        }
        for (int x = xl; x < xr; x++) {
            float px = x + 0.5f - x0;
            float t = Clamp01((px * dx + py * dy) * inv);
            float ex = px - t * dx, ey = py - t * dy;
            float cov = Edge(c, sqrtf(ex * ex + ey * ey) - (hw0 + t * (hw1 - hw0)));
            if (cov > 0.0f) Put(c, x, y, cov);
        }
    }
}

void CanvasDisc(Canvas* c, float cx, float cy, float r)
{
    CanvasSegment(c, cx, cy, cx, cy, r);
}

void CanvasPolygon(Canvas* c, const float* xy, int n, float round)
{
    if (n < 3 || n > 16) return;
    float x[16], y[16], area = 0;
    for (int i = 0; i < n; i++) {
        const int k = (i + 1) % n;
        area += xy[2 * i] * xy[2 * k + 1] - xy[2 * k] * xy[2 * i + 1];
    }
    if (area == 0.0f) return;
    // Every edge moves in by round; growing the smaller shape by that much again rounds its corners.
    const float in = area > 0 ? round : -round;
    float l = 1e9f, t = 1e9f, r = -1e9f, b = -1e9f;
    for (int i = 0; i < n; i++) {
        const float *p = &xy[2 * ((i + n - 1) % n)], *q = &xy[2 * i], *s = &xy[2 * ((i + 1) % n)];
        const float ax = q[0] - p[0], ay = q[1] - p[1], bx = s[0] - q[0], by = s[1] - q[1];
        const float la = Maxf(sqrtf(ax * ax + ay * ay), 1e-6f), lb = Maxf(sqrtf(bx * bx + by * by), 1e-6f);
        const float nx = -ay / la - by / lb, ny = ax / la + bx / lb;      // both edges' normals, pointing in
        const float k = in / Maxf(1.0f + (ax * bx + ay * by) / (la * lb), 0.05f);
        x[i] = q[0] + nx * k;
        y[i] = q[1] + ny * k + c->drop;
        l = Minf(l, x[i]);
        r = Maxf(r, x[i]);
        t = Minf(t, y[i]);
        b = Maxf(b, y[i]);
    }
    const float pad = round + 1.0f + c->soft;
    RECT rr;
    if (!Range(c, l - pad, t - pad, r + pad, b + pad, &rr)) return;
    for (int row = rr.top; row < rr.bottom; row++) {
        const float py = row + 0.5f;
        for (int col = rr.left; col < rr.right; col++) {
            const float px = col + 0.5f;
            float best = 1e18f;
            bool inside = false;
            for (int i = 0, j = n - 1; i < n; j = i++) {
                const float ex = x[j] - x[i], ey = y[j] - y[i], wx = px - x[i], wy = py - y[i];
                const float len2 = ex * ex + ey * ey, k = len2 > 0.0f ? Clamp01((wx * ex + wy * ey) / len2) : 0.0f;
                const float dx = wx - ex * k, dy = wy - ey * k;
                best = Minf(best, dx * dx + dy * dy);
                if ((y[i] > py) != (y[j] > py) && px < ex * (py - y[i]) / ey + x[i]) inside = !inside;
            }
            const float d = sqrtf(best), cov = Edge(c, (inside ? -d : d) - round);
            if (cov > 0.0f) Put(c, col, row, cov);
        }
    }
}
void CanvasRoundRect(Canvas* c, float l, float t, float r, float b, float radius)
{
    RECT rr;
    t += c->drop;
    b += c->drop;
    const float pad = 1.0f + c->soft;
    if (r <= l || b <= t || !Range(c, l - pad, t - pad, r + pad, b + pad, &rr)) return;
    float cx = (l + r) * 0.5f, cy = (t + b) * 0.5f, hx = (r - l) * 0.5f, hy = (b - t) * 0.5f;
    float rad = Minf(radius, Minf(hx, hy));
    // The middle, away from edges and corners, is all covered.
    const float edge = Maxf(rad, 0.0f) + pad;
    const int midL = (int)Maxf(ceilf(l + edge), (float)rr.left), midR = (int)Minf(floorf(r - edge), (float)rr.right);
    for (int y = rr.top; y < rr.bottom; y++) {
        float qy = fabsf(y + 0.5f - cy) - (hy - rad);
        const bool mid = midR > midL && y >= t + edge && y + 1 <= b - edge;
        // A shadow leaves it out: the shape goes on top of it.
        if (mid && c->soft <= 0.0f) FillMemory(&c->mask[(y - c->maskY) * c->maskW + (midL - c->maskX)], midR - midL, 255);
        for (int x = rr.left; x < rr.right; x++) {
            if (mid && x == midL) x = midR;
            if (x >= rr.right) break;
            float qx = fabsf(x + 0.5f - cx) - (hx - rad);
            float ox = Maxf(qx, 0.0f), oy = Maxf(qy, 0.0f);
            float cov = Edge(c, sqrtf(ox * ox + oy * oy) + Minf(Maxf(qx, qy), 0.0f) - rad);
            if (cov > 0.0f) Put(c, x, y, cov);
        }
    }
}

// Anti-aliased rounded border drawn strictly inside (l,t,r,b), matching LiteStart's Outline().
void CanvasRoundRectStroke(Canvas* c, float l, float t, float r, float b, float radius, float width)
{
    if (r <= l || b <= t || width <= 0.0f) return;
    t += c->drop;
    b += c->drop;
    float hw = width * 0.5f;
    float il = l + hw, it = t + hw, ir = r - hw, ib = b - hw;
    if (ir <= il || ib <= it) {
        CanvasRoundRect(c, l, t - c->drop, r, b - c->drop, radius);
        return;
    }
    RECT rr;
    const float pad = 1.0f + c->soft, corner = Maxf(radius, 0.0f) + pad;
    if (!Range(c, l - pad, t - pad, r + pad, b + pad, &rr)) return;
    // The hollow middle, where nothing is drawn.
    const int holeL = (int)ceilf(l + Maxf(corner, width + pad)), holeR = (int)floorf(r - Maxf(corner, width + pad));
    const float holeT = t + width + pad, holeB = b - width - pad;
    float cx = (il + ir) * 0.5f, cy = (it + ib) * 0.5f, hx = (ir - il) * 0.5f, hy = (ib - it) * 0.5f;
    float rad = Maxf(0.0f, Minf(radius - hw, Minf(hx, hy)));
    for (int y = rr.top; y < rr.bottom; y++) {
        float qy = fabsf(y + 0.5f - cy) - (hy - rad);
        const bool hole = y > holeT && y + 1 < holeB && holeR > holeL;
        for (int x = rr.left; x < rr.right; x++) {
            if (hole && x >= holeL && x < holeR) x = holeR;
            if (x >= rr.right) break;
            float qx = fabsf(x + 0.5f - cx) - (hx - rad);
            float ox = Maxf(qx, 0.0f), oy = Maxf(qy, 0.0f);
            float sd = sqrtf(ox * ox + oy * oy) + Minf(Maxf(qx, qy), 0.0f) - rad;
            float cov = Edge(c, fabsf(sd) - hw);
            if (cov > 0.0f) Put(c, x, y, cov);
        }
    }
}

void CanvasMask(Canvas* c, const BYTE* alpha, const RECT& r)
{
    RECT part;
    if (!IntersectRect(&part, &r, &c->clip)) return;
    UnionRect(&c->used, &c->used, &part);
    for (int y = part.top; y < part.bottom; y++) {
        const BYTE* from = alpha + (SIZE_T)(y - r.top) * (r.right - r.left) + (part.left - r.left);
        BYTE* m = &c->mask[(y - c->maskY) * c->maskW + (part.left - c->maskX)];
        for (int x = part.left; x < part.right; x++, m++, from++)
            if (*from > *m) *m = *from;
    }
}

static inline bool Empty8(const BYTE* m)
{
    return *(const UNALIGNED unsigned long long*)m == 0;
}

void CanvasFill(Canvas* c, DWORD rgb, int alpha)
{
    RECT u = c->used;
    if (IsRectEmpty(&u)) return;
    int sr = (rgb >> 16) & 0xFF, sg = (rgb >> 8) & 0xFF, sb = rgb & 0xFF;
    for (int y = u.top; y < u.bottom; y++) {
        BYTE* m = &c->mask[(y - c->maskY) * c->maskW + (u.left - c->maskX)];
        DWORD* d = &c->px[(y - c->oy) * c->stride + (u.left - c->ox)];
        for (int x = u.left; x < u.right; x++, m++, d++) {
            int v = *m;
            if (!v) {
                if (u.right - x >= 8 && Empty8(m)) x += 7, m += 7, d += 7;
                continue;
            }
            *m = 0;
            int a = (v * alpha + 127) / 255, na = 255 - a;
            DWORD p = *d;
            if (a == 255) {
                *d = (p & 0xFF000000) | (rgb & 0xFFFFFF);
                continue;
            }
            int dr = (p >> 16) & 0xFF, dg = (p >> 8) & 0xFF, db = p & 0xFF;
            dr = (dr * na + sr * a + 127) / 255;
            dg = (dg * na + sg * a + 127) / 255;
            db = (db * na + sb * a + 127) / 255;
            *d = (p & 0xFF000000) | (dr << 16) | (dg << 8) | db;
        }
    }
    SetRectEmpty(&c->used);
}

void CanvasFillImage(Canvas* c, const DWORD* img, const RECT& imgRect)
{
    RECT u = c->used;
    if (IsRectEmpty(&u)) return;
    int iw = imgRect.right - imgRect.left;
    for (int y = u.top; y < u.bottom; y++) {
        BYTE* m = &c->mask[(y - c->maskY) * c->maskW + (u.left - c->maskX)];
        DWORD* d = &c->px[(y - c->oy) * c->stride + (u.left - c->ox)];
        bool rowIn = y >= imgRect.top && y < imgRect.bottom;
        for (int x = u.left; x < u.right; x++, m++, d++) {
            int v = *m;
            if (!v) {
                if (u.right - x >= 8 && Empty8(m)) x += 7, m += 7, d += 7;
                continue;
            }
            *m = 0;
            if (!rowIn || x < imgRect.left || x >= imgRect.right) continue;
            DWORD s = img[(SIZE_T)(y - imgRect.top) * iw + (x - imgRect.left)];
            int na = 255 - v;
            DWORD p = *d;
            int dr = (((p >> 16) & 0xFF) * na + ((s >> 16) & 0xFF) * v + 127) / 255;
            int dg = (((p >> 8) & 0xFF) * na + ((s >> 8) & 0xFF) * v + 127) / 255;
            int db = ((p & 0xFF) * na + (s & 0xFF) * v + 127) / 255;
            *d = (p & 0xFF000000) | (dr << 16) | (dg << 8) | db;
        }
    }
    SetRectEmpty(&c->used);
}

DWORD ShadowColor(DWORD rgb)
{
    const DWORD r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    return 3 * r + 6 * g + b < 800 ? 0xFFFFFF : 0x000000;   // below about 30% brightness a dark shadow would not show
}

DWORD HsvToRgb(float h, float s, float v)
{
    while (h >= 360.0f) h -= 360.0f;
    while (h < 0.0f) h += 360.0f;
    float c = v * s, hp = h / 60.0f;
    float x = c * (1.0f - fabsf(fmodf(hp, 2.0f) - 1.0f));
    float r = 0, g = 0, b = 0;
    int sector = (int)hp;
    if (sector == 0) { r = c; g = x; }
    else if (sector == 1) { r = x; g = c; }
    else if (sector == 2) { g = c; b = x; }
    else if (sector == 3) { g = x; b = c; }
    else if (sector == 4) { r = x; b = c; }
    else { r = c; b = x; }
    float m = v - c;
    auto B = [&](float f) { int i = (int)((f + m) * 255.0f + 0.5f); return (DWORD)(i < 0 ? 0 : i > 255 ? 255 : i); };
    return (B(r) << 16) | (B(g) << 8) | B(b);
}

void RgbToHsv(DWORD rgb, float* h, float* s, float* v)
{
    float r = ((rgb >> 16) & 0xFF) / 255.0f, g = ((rgb >> 8) & 0xFF) / 255.0f, b = (rgb & 0xFF) / 255.0f;
    float mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
    float mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    float d = mx - mn;
    float hue = 0;
    if (d > 0) {
        if (mx == r) hue = 60.0f * fmodf((g - b) / d, 6.0f);
        else if (mx == g) hue = 60.0f * ((b - r) / d + 2.0f);
        else hue = 60.0f * ((r - g) / d + 4.0f);
        if (hue < 0) hue += 360.0f;
    }
    *h = hue;
    *s = mx > 0 ? d / mx : 0;
    *v = mx;
}
