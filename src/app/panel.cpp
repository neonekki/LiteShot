#include "app/panel.h"
#include <dwrite_2.h>
#include <emmintrin.h>
#include <math.h>
#include "common/log.h"

#pragma optimize("gt", on)   // speed over size: these loops run for every pixel

LiteLook g_look;

static int Sc(int px, UINT dpi) { return MulDiv(px, (int)dpi, 96); }

// A buffer that only grows. The old content is lost.
static bool Grow(void** p, SIZE_T* cap, SIZE_T need)
{
    if (*cap >= need) return true;
    if (*p) HeapFree(GetProcessHeap(), 0, *p);
    *p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, need);
    *cap = *p ? need : 0;
    return *p != nullptr;
}

static void* g_mask;      // canvas coverage, all zero between shapes
static SIZE_T g_maskCap;
static void* g_cells;     // the acrylic's small picture
static SIZE_T g_cellCap;

// ---- text and icons

static IDWriteFactory2* g_dw;

static inline int Div255(int x) { return ((x + 128) * 257) >> 16; }

// Direct2D's correction for gray antialiasing at Windows' default gamma (1.8) and contrast (1): coverage blended as it
// is makes black text too heavy and white text too thin. Cached per RGB color so hover frames never recompute it.
static const BYTE* ContrastTableFor(DWORD rgb)
{
    rgb &= 0xFFFFFF;
    static struct Entry { DWORD rgb; bool set; BYTE table[256]; } cache[8];
    static int next;
    for (const Entry& e : cache)
        if (e.set && e.rgb == rgb) return e.table;
    Entry& e = cache[next++ & 7];
    e.rgb = rgb;
    e.set = true;
    const float r = ((rgb >> 16) & 255) / 255.f, g = ((rgb >> 8) & 255) / 255.f, b = (rgb & 255) / 255.f;
    const float light = .30f * r + .59f * g + .11f * b;
    float k = 3.f - 4.f * light;
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    for (int i = 0; i < 256; i++) {
        float a = i / 255.f;
        a = a * (k + 1) / (a * k + 1);
        a += a * (1 - a) * ((.1469f * light - .8911f) * a + (1.4644f * light - .3234f));
        e.table[i] = (BYTE)(a <= 0 ? 0 : a >= 1 ? 255 : a * 255.f + .5f);
    }
    return e.table;
}

// Draws a layout's glyphs into a canvas.
class GlyphSink : public IDWriteTextRenderer {
public:
    Canvas* c;
    unsigned argb;
    const BYTE* table;

    HRESULT __stdcall QueryInterface(REFIID id, void** out) override
    {
        const bool mine = id == __uuidof(IUnknown) || id == __uuidof(IDWritePixelSnapping) || id == __uuidof(IDWriteTextRenderer);
        *out = mine ? this : nullptr;
        return mine ? S_OK : E_NOINTERFACE;
    }
    ULONG __stdcall AddRef() override { return 1; }    // lives on the stack of UiText
    ULONG __stdcall Release() override { return 1; }
    HRESULT __stdcall IsPixelSnappingDisabled(void*, BOOL* off) override { *off = FALSE; return S_OK; }
    HRESULT __stdcall GetCurrentTransform(void*, DWRITE_MATRIX* m) override { *m = { 1, 0, 0, 1, 0, 0 }; return S_OK; }
    HRESULT __stdcall GetPixelsPerDip(void*, FLOAT* v) override { *v = 1; return S_OK; }
    HRESULT __stdcall DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; }
    HRESULT __stdcall DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
    HRESULT __stdcall DrawInlineObject(void* ctx, FLOAT x, FLOAT y, IDWriteInlineObject* o, BOOL side, BOOL rtl,
                                       IUnknown* fx) override
    {
        return o->Draw(ctx, this, x, y, side, rtl, fx);   // the "..." of a cut text
    }
    HRESULT __stdcall DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN* run,
                                   const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override
    {
        IDWriteGlyphRunAnalysis* an = nullptr;
        HRESULT hr = g_dw->CreateGlyphRunAnalysis(run, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, mode,
                                                  DWRITE_GRID_FIT_MODE_DEFAULT, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, x,
                                                  floorf(y + .5f), &an);
        if (FAILED(hr)) return hr;
        RECT b, u;
        BYTE stack[4096], *cov = stack;
        if (SUCCEEDED(an->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &b)) && IntersectRect(&u, &b, &c->clip)) {
            const int w = b.right - b.left;
            const UINT32 size = (UINT32)(w * (b.bottom - b.top));
            if (size > sizeof stack) cov = (BYTE*)HeapAlloc(GetProcessHeap(), 0, size);
            if (cov && SUCCEEDED(an->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &b, cov, size))) Blend(u, b, w, cov);
            if (cov && cov != stack) HeapFree(GetProcessHeap(), 0, cov);
        }
        an->Release();
        return S_OK;
    }

private:
    void Blend(const RECT& u, const RECT& b, int w, const BYTE* cov)
    {
        const int full = (int)(argb >> 24), sr = (argb >> 16) & 255, sg = (argb >> 8) & 255, sb = argb & 255;
        for (int y = u.top; y < u.bottom; y++) {
            const BYTE* m = cov + (SIZE_T)(y - b.top) * w + (u.left - b.left);
            DWORD* d = c->px + (SIZE_T)(y - c->oy) * c->stride + (u.left - c->ox);
            for (int x = u.left; x < u.right; x++, m++, d++) {
                if (!*m) continue;
                const int a = Div255(table[*m] * full), na = 255 - a;
                const DWORD p = *d;
                *d = (p & 0xFF000000) | (DWORD)Div255(((p >> 16) & 255) * na + sr * a) << 16 |
                     (DWORD)Div255(((p >> 8) & 255) * na + sg * a) << 8 | (DWORD)Div255((p & 255) * na + sb * a);
            }
        }
    }
};

struct UiFormat {
    float px;
    UiFont font;
    wchar_t face[LF_FACESIZE];
    IDWriteTextFormat* f;
    IDWriteInlineObject* dots;
};
static UiFormat g_formats[24];
static int g_formatCount;

static float TextScale()   // Settings > Accessibility > Text size
{
    static float scale;
    if (!scale) scale = (float)LiteRegDword(L"Software\\Microsoft\\Accessibility", L"TextScaleFactor", 100) / 100.f;
    return scale < 1.f ? 1.f : scale > 2.25f ? 2.25f : scale;
}

static IDWriteTextFormat* Format(float size, UiFont font, UINT dpi, const wchar_t* face)
{
    if (!g_dw) {
        typedef HRESULT(WINAPI * CreateFn)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);
        HMODULE dll = LoadLibraryExW(L"dwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        CreateFn create = dll ? (CreateFn)(void*)GetProcAddress(dll, "DWriteCreateFactory") : nullptr;
        if (!create || FAILED(create(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2), (IUnknown**)&g_dw))) {
            LogError(L"DirectWrite did not start: the bars have no text");
            return nullptr;
        }
    }
    const float px = size * dpi / 96.f * (font == UI_ICON ? 1.f : TextScale());
    const wchar_t* name = face ? face : font == UI_ICON ? L"Segoe Fluent Icons" : L"Segoe UI Variable Text";
    for (int i = 0; i < g_formatCount; i++)
        if (g_formats[i].px == px && g_formats[i].font == font && !lstrcmpiW(g_formats[i].face, name)) return g_formats[i].f;
    if (g_formatCount == ARRAYSIZE(g_formats)) {   // full, after a long scroll through the font list: start over
        IDWriteFactory2* keep = g_dw;
        g_dw = nullptr;
        UiFree();
        g_dw = keep;
    }
    UiFormat& n = g_formats[g_formatCount];
    if (FAILED(g_dw->CreateTextFormat(name, nullptr, font == UI_STRONG ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                      DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"en-us", &n.f)))
        return nullptr;
    n.f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    n.f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (SUCCEEDED(g_dw->CreateEllipsisTrimmingSign(n.f, &n.dots))) {
        const DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        n.f->SetTrimming(&trim, n.dots);
    }
    n.px = px;
    n.font = font;
    lstrcpynW(n.face, name, LF_FACESIZE);
    g_formatCount++;
    return n.f;
}

static IDWriteTextLayout* Lay(const wchar_t* text, float size, UiFont font, UINT dpi, const wchar_t* face, float w, float h)
{
    IDWriteTextFormat* f = Format(size, font, dpi, face);
    IDWriteTextLayout* l = nullptr;
    if (!f || FAILED(g_dw->CreateTextLayout(text, (UINT32)lstrlenW(text), f, w, h, &l))) return nullptr;
    return l;
}

int UiWidth(const wchar_t* text, float size, UiFont font, UINT dpi)
{
    IDWriteTextLayout* l = Lay(text, size, font, dpi, nullptr, 10000, 100);
    DWRITE_TEXT_METRICS m = {};
    if (l) {
        l->GetMetrics(&m);
        l->Release();
    }
    return (int)ceilf(m.widthIncludingTrailingWhitespace);
}

void UiText(Canvas* c, const wchar_t* text, RECT r, float size, UiFont font, UINT dpi, unsigned argb, int align,
            const wchar_t* face)
{
    RECT test;
    if (!text[0] || !IntersectRect(&test, &r, &c->clip)) return;
    IDWriteTextLayout* l = Lay(text, size, font, dpi, face, (float)(r.right - r.left), (float)(r.bottom - r.top));
    if (!l) return;
    l->SetTextAlignment(align == UI_CENTER ? DWRITE_TEXT_ALIGNMENT_CENTER
                        : align == UI_RIGHT ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    GlyphSink sink;
    sink.c = c;
    sink.argb = argb;
    sink.table = ContrastTableFor(argb);
    l->Draw(nullptr, &sink, (float)r.left, (float)r.top);
    l->Release();
}

void UiFree()
{
    for (int i = 0; i < g_formatCount; i++) {
        if (g_formats[i].dots) g_formats[i].dots->Release();
        g_formats[i].f->Release();
        ZeroMemory(&g_formats[i], sizeof(UiFormat));
    }
    g_formatCount = 0;
    if (g_dw) g_dw->Release();
    g_dw = nullptr;
}

// ---- pixels

void DimRow(DWORD* dst, const DWORD* src, int n, int k)
{
    const __m128i zero = _mm_setzero_si128(), mul = _mm_set1_epi16((short)k);
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        const __m128i p = _mm_loadu_si128((const __m128i*)(src + i));
        const __m128i lo = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(p, zero), mul), 8);
        const __m128i hi = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpackhi_epi8(p, zero), mul), 8);
        _mm_storeu_si128((__m128i*)(dst + i), _mm_packus_epi16(lo, hi));
    }
    for (; i < n; i++) {
        const DWORD p = src[i];
        dst[i] = (((p & 0xFF00FF) * k >> 8) & 0xFF00FF) | (((p & 0xFF00) * k >> 8) & 0xFF00);
    }
}

void FillBox(DWORD* px, int stride, const RECT& r, DWORD rgb, int alpha)
{
    const int na = 255 - alpha, sr = (int)((rgb >> 16) & 255) * alpha, sg = (int)((rgb >> 8) & 255) * alpha,
              sb = (int)(rgb & 255) * alpha;
    for (int y = r.top; y < r.bottom; y++) {
        DWORD* d = px + (SIZE_T)y * stride;
        for (int x = r.left; x < r.right; x++) {
            const DWORD p = d[x];
            d[x] = (p & 0xFF000000) | (DWORD)Div255(((p >> 16) & 255) * na + sr) << 16 |
                   (DWORD)Div255(((p >> 8) & 255) * na + sg) << 8 | (DWORD)Div255((p & 255) * na + sb);
        }
    }
}

void FillArgb(Canvas* c, unsigned argb, float k)
{
    CanvasFill(c, argb & 0xFFFFFF, (int)((argb >> 24) * k + .5f));
}

float Ease(float t, float x1, float y1, float x2, float y2)
{
    if (t <= 0) return 0;
    if (t >= 1) return 1;
    float lo = 0, hi = 1, s = t;
    for (int i = 0; i < 14; i++) {   // s where the curve's x is t
        const float n = 1 - s, x = 3 * n * n * s * x1 + 3 * n * s * s * x2 + s * s * s;
        if (x < t) lo = s;
        else hi = s;
        s = (lo + hi) / 2;
    }
    const float n = 1 - s;
    return 3 * n * n * s * y1 + 3 * n * s * s * y2 + s * s * s;
}

// ---- acrylic

static float Lum(const float* c) { return .3f * c[0] + .59f * c[1] + .11f * c[2]; }

// The hue and saturation of c with another luminosity, the way Direct2D's luminosity blend does it. Values are 0..255.
static void SetLum(const float* c, float lum, float* out)
{
    const float d = lum - Lum(c);
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 3; i++) {
        out[i] = c[i] + d;
        lo = out[i] < lo ? out[i] : lo;
        hi = out[i] > hi ? out[i] : hi;
    }
    for (int i = 0; i < 3; i++) {
        if (lo < 0) out[i] = lum + (out[i] - lum) * lum / (lum - lo);
        if (hi > 255) out[i] = lum + (out[i] - lum) * (255 - lum) / (hi - lum);
    }
}

// WinUI's recipe: the blurred picture gets the tint's luminosity, then some of the tint's own color.
static void Tint(float* c, const LiteMaterial& m)
{
    const float tint[3] = { (float)((m.tint >> 16) & 255), (float)((m.tint >> 8) & 255), (float)(m.tint & 255) };
    float t[3];
    SetLum(c, Lum(tint), t);
    for (int i = 0; i < 3; i++) c[i] += (t[i] - c[i]) * m.luminosity;
    SetLum(tint, Lum(c), t);
    for (int i = 0; i < 3; i++) c[i] += (t[i] - c[i]) * m.tintOpacity;
}

// One box pass over n colors, step apart, edges repeated. line holds n colors.
static void BoxPass(float* px, int n, int step, int rad, float* line)
{
    for (int i = 0; i < n * 3; i++) line[i] = px[(i / 3) * step * 3 + i % 3];
    const float inv = 1.f / (2 * rad + 1);
    for (int ch = 0; ch < 3; ch++) {
        float sum = 0;
        for (int i = -rad; i <= rad; i++) sum += line[(i < 0 ? 0 : i >= n ? n - 1 : i) * 3 + ch];
        for (int i = 0; i < n; i++) {
            px[i * step * 3 + ch] = sum * inv;
            const int in = i + rad + 1, out = i - rad;
            sum += line[(in >= n ? n - 1 : in) * 3 + ch] - line[(out < 0 ? 0 : out) * 3 + ch];
        }
    }
}

// The blur is WinUI's (30 px). It works on cells of 8 x 8 px at 100%, which nobody can tell from the full size.
static bool Acrylic(Layer* l, const RECT& monitor, UINT dpi, const LiteMaterial& m, SceneFn scene)
{
    const int cell = Sc(8, dpi), rad = 3;
    RECT src = l->box, in;
    InflateRect(&src, 10 * cell, 10 * cell);
    if (!IntersectRect(&in, &src, &monitor)) return false;
    const int gw = (in.right - in.left + cell - 1) / cell, gh = (in.bottom - in.top + cell - 1) / cell;
    const int side = gw > gh ? gw : gh;
    if (cell > kSceneRows || !Grow(&g_cells, &g_cellCap, (SIZE_T)(gw * gh + side + gw) * 3 * sizeof(float))) return false;
    float *grid = (float*)g_cells, *line = grid + gw * gh * 3, *row = line + side * 3;

    for (int gy = 0; gy < gh; gy++) {
        const int top = in.top + gy * cell;
        const RECT r = { in.left, top, in.right, top + cell < in.bottom ? top + cell : in.bottom };
        int stride;
        const DWORD* px = scene(r, &stride);
        if (!px) return false;
        const int rows = r.bottom - r.top;
        for (int gx = 0; gx < gw; gx++) {
            const int x0 = gx * cell, x1 = x0 + cell < r.right - r.left ? x0 + cell : r.right - r.left;
            unsigned sr = 0, sg = 0, sb = 0;
            for (int y = 0; y < rows; y++)
                for (int x = x0; x < x1; x++) {
                    const DWORD p = px[(SIZE_T)y * stride + x];
                    sr += (p >> 16) & 255;
                    sg += (p >> 8) & 255;
                    sb += p & 255;
                }
            float* g = grid + (gy * gw + gx) * 3;
            const float inv = 1.f / (rows * (x1 - x0));
            g[0] = sr * inv;
            g[1] = sg * inv;
            g[2] = sb * inv;
        }
    }
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < gh; y++) BoxPass(grid + y * gw * 3, gw, 1, rad, line);
        for (int x = 0; x < gw; x++) BoxPass(grid + x * 3, gh, gw, rad, line);
    }
    for (int i = 0; i < gw * gh; i++) Tint(grid + i * 3, m);

    const int w = l->box.right - l->box.left, h = l->box.bottom - l->box.top;
    for (int y = 0; y < h; y++) {
        const float fy = (l->box.top + y + .5f - in.top) / cell - .5f;
        const int y0 = (int)floorf(fy);
        const float ty = fy - y0;
        const float* a = grid + (y0 < 0 ? 0 : y0 >= gh ? gh - 1 : y0) * gw * 3;
        const float* b = grid + (y0 + 1 < 0 ? 0 : y0 + 1 >= gh ? gh - 1 : y0 + 1) * gw * 3;
        for (int i = 0; i < gw * 3; i++) row[i] = a[i] + (b[i] - a[i]) * ty;
        DWORD* d = l->plate + (SIZE_T)y * w;
        for (int x = 0; x < w; x++) {
            const float fx = (l->box.left + x + .5f - in.left) / cell - .5f;
            int x0 = (int)floorf(fx);
            const float tx = fx - x0;
            const float* p = row + (x0 < 0 ? 0 : x0 >= gw ? gw - 1 : x0) * 3;
            const float* q = row + (x0 + 1 < 0 ? 0 : x0 + 1 >= gw ? gw - 1 : x0 + 1) * 3;
            const int cr = (int)(p[0] + (q[0] - p[0]) * tx + .5f), cg = (int)(p[1] + (q[1] - p[1]) * tx + .5f),
                      cb = (int)(p[2] + (q[2] - p[2]) * tx + .5f);
            d[x] = 0xFF000000 | (DWORD)cr << 16 | (DWORD)cg << 8 | (DWORD)cb;
        }
    }
    return true;
}

// ---- layers

RECT LayerFull(const RECT& box, UINT dpi)
{
    const int pad = Sc(24, dpi);
    return RECT{ box.left - pad, box.top - Sc(18, dpi), box.right + pad, box.bottom + Sc(32, dpi) };
}

bool LayerPlate(Layer* l, const RECT& box, const RECT& monitor, UINT dpi, bool acrylic, bool lite, SceneFn scene)
{
    const SIZE_T n = (SIZE_T)(box.right - box.left) * (box.bottom - box.top);
    l->box = box;
    l->full = LayerFull(box, dpi);
    if (!Grow((void**)&l->plate, &l->plateCap, n * sizeof(DWORD))) return false;
    LiteMaterial m = g_look.c.flyout;
    if (lite && !g_look.highContrast) {
        if (!g_look.light) {
            // Lite dark acrylic uses a deep smoked-glass tint (honoring blur_strength via m.luminosity), matching LiteStart.
            m.tint = g_look.oled ? 0x000000u : 0x0E0E10u;
            if (m.tintOpacity > .30f) m.tintOpacity = .30f;
            m.solid = g_look.oled ? 0x0A0A0Au : 0x141416u;
        } else {
            m.tint = 0xF8F8FAu;
            m.solid = 0xF5F5F7u;
        }
    }
    if (acrylic && g_look.transparency && Acrylic(l, monitor, dpi, m, scene)) return true;
    for (SIZE_T i = 0; i < n; i++) l->plate[i] = 0xFF000000 | m.solid;
    return true;
}

bool LayerBegin(Layer* l, Canvas* c)
{
    const int fw = l->full.right - l->full.left, fh = l->full.bottom - l->full.top;
    const int w = l->box.right - l->box.left, h = l->box.bottom - l->box.top;
    if (!l->plate || !Grow((void**)&l->px, &l->cap, (SIZE_T)fw * fh * sizeof(DWORD)) || !Grow(&g_mask, &g_maskCap, (SIZE_T)w * h))
        return false;
    DWORD* in = l->px + (SIZE_T)(l->box.top - l->full.top) * fw + (l->box.left - l->full.left);
    for (int y = 0; y < h; y++) CopyMemory(in + (SIZE_T)y * fw, l->plate + (SIZE_T)y * w, (SIZE_T)w * sizeof(DWORD));
    return CanvasInit(c, l->px, fw, l->full.left, l->full.top, l->box, nullptr, (BYTE*)g_mask, (int)g_maskCap);
}

// How much of a pixel lies inside a rounded rectangle.
static float Inside(float x, float y, const RECT& r, float rad)
{
    const float hx = (r.right - r.left) * .5f, hy = (r.bottom - r.top) * .5f;
    const float qx = fabsf(x - (r.left + hx)) - (hx - rad), qy = fabsf(y - (r.top + hy)) - (hy - rad);
    const float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0, in = qx > qy ? qx : qy;
    const float d = .5f - (sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - rad);
    return d < 0 ? 0 : d > 1 ? 1 : d;
}

// The shadow of a box along one axis: the box blurred by a Gaussian. Windows' blur of n px is a sigma of n / 2.
static void ShadowLine(float* out, int from, int to, int a, int b, float sigma)
{
    const float k = 1.f / (1.41421356f * sigma);
    for (int i = from; i < to; i++) out[i - from] = .5f * (erff((i + .5f - a) * k) - erff((i + .5f - b) * k));
}

// Cached shadow+border frame data keyed by (w, h, dpi, radius, depth, light, highContrast, stroke):
// hover/press/pill frames skip HeapAlloc, erff, and sqrtf completely.
struct EdgeCache {
    int w, h, radius, depth;
    UINT dpi;
    bool light, highContrast;
    unsigned stroke;
    int fw, fh, corner;
    RECT inRel;          // in relative to f.left, f.top
    float* cov;          // fw * fh (only non-middle/corner pixels matter; compact full frame for simplicity)
    DWORD* back;         // premultiplied border+shadow pixel (with alpha in top byte) when cov < 1
    SIZE_T cap;
};
static EdgeCache g_edges[6];
static int g_edgeNext;

static void EdgeCacheFree()
{
    for (EdgeCache& e : g_edges) {
        if (e.cov) HeapFree(GetProcessHeap(), 0, e.cov);
        if (e.back) HeapFree(GetProcessHeap(), 0, e.back);
        ZeroMemory(&e, sizeof(e));
    }
    g_edgeNext = 0;
}

static const EdgeCache* EdgeCacheGet(const Layer* l, UINT dpi, int radius, int depth)
{
    const RECT &o = l->box, &f = l->full;
    const int w = o.right - o.left, h = o.bottom - o.top;
    const unsigned stroke = g_look.c.flyoutStroke;
    for (const EdgeCache& e : g_edges) {
        if (e.cov && e.w == w && e.h == h && e.dpi == dpi && e.radius == radius && e.depth == depth &&
            e.light == g_look.light && e.highContrast == g_look.highContrast && e.stroke == stroke)
            return &e;
    }
    EdgeCache& e = g_edges[g_edgeNext++ % ARRAYSIZE(g_edges)];
    const int fw = f.right - f.left, fh = f.bottom - f.top;
    const SIZE_T total = (SIZE_T)fw * fh;
    if (total > e.cap) {
        if (e.cov) HeapFree(GetProcessHeap(), 0, e.cov);
        if (e.back) HeapFree(GetProcessHeap(), 0, e.back);
        e.cov = (float*)HeapAlloc(GetProcessHeap(), 0, total * sizeof(float));
        e.back = (DWORD*)HeapAlloc(GetProcessHeap(), 0, total * sizeof(DWORD));
        e.cap = (e.cov && e.back) ? total : 0;
        if (!e.cap) return nullptr;
    }
    e.w = w; e.h = h; e.dpi = dpi; e.radius = radius; e.depth = depth;
    e.light = g_look.light; e.highContrast = g_look.highContrast; e.stroke = stroke;
    e.fw = fw; e.fh = fh;

    const int line = Sc(1, dpi) + (g_look.highContrast ? 1 : 0);
    const float maxRad = (w < h ? w : h) * .5f;
    float rad = (float)Sc(radius, dpi);
    if (rad > maxRad) rad = maxRad;
    const float inner = rad > line ? rad - line : 0;
    const RECT oRel = { o.left - f.left, o.top - f.top, o.right - f.left, o.bottom - f.top };
    RECT in = oRel;
    InflateRect(&in, -line, -line);
    e.inRel = in;
    e.corner = (int)rad + 1;

    float* s = (float*)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)(fw + fh) * 2 * sizeof(float));
    const float power = g_look.highContrast || !s ? 0.f : g_look.light ? 1.f : 2.f;
    const int drop = Sc(depth / 2, dpi);
    float *ax = s, *bx = s + fw, *ay = s + 2 * fw, *by = ay + fh;
    if (power > 0) {
        ShadowLine(ax, 0, fw, oRel.left, oRel.right, Sc(100, dpi) / 100.f);
        ShadowLine(ay, 0, fh, oRel.top, oRel.bottom, Sc(100, dpi) / 100.f);
        ShadowLine(bx, 0, fw, oRel.left, oRel.right, Sc(depth * 50, dpi) / 100.f);
        ShadowLine(by, 0, fh, oRel.top + drop, oRel.bottom + drop, Sc(depth * 50, dpi) / 100.f);
    }
    const float sa = (stroke >> 24) / 255.f;
    const bool skipCorners = oRel.left + e.corner < oRel.right - e.corner;
    for (int y = 0; y < fh; y++) {
        float* cRow = e.cov + (SIZE_T)y * fw;
        DWORD* bRow = e.back + (SIZE_T)y * fw;
        const bool middle = y >= oRel.top + e.corner && y < oRel.bottom - e.corner && in.left < in.right;
        for (int x = 0; x < fw; x++) {
            if (middle && x == in.left) x = in.right;
            else if (skipCorners && y >= in.top && y < in.bottom && x == oRel.left + e.corner) x = oRel.right - e.corner;
            const float cov = Inside(x + .5f, y + .5f, in, inner), ring = Inside(x + .5f, y + .5f, oRel, rad) - cov;
            float shade = 0;
            if (power > 0)
                shade = 1 - (1 - .12f * power * ax[x] * ay[y]) * (1 - .14f * power * bx[x] * by[y]);
            const float rs = ring > 0 ? sa * ring : 0;
            const float extA = (rs + shade * (1 - rs)) * (1 - cov);
            const float extScale = rs * (1 - cov);
            cRow[x] = cov;
            bRow[x] = (DWORD)(extA * 255.f + .5f) << 24
                    | (DWORD)(((stroke >> 16) & 255) * extScale + .5f) << 16
                    | (DWORD)(((stroke >> 8) & 255) * extScale + .5f) << 8
                    | (DWORD)((stroke & 255) * extScale + .5f);
        }
    }
    if (s) HeapFree(GetProcessHeap(), 0, s);
    return &e;
}

void LayerEnd(Layer* l, UINT dpi, int radius, int depth)
{
    const EdgeCache* e = EdgeCacheGet(l, dpi, radius, depth);
    if (!e) return;
    const RECT &o = l->box, &f = l->full;
    const int fw = e->fw, fh = e->fh;
    const RECT oRel = { o.left - f.left, o.top - f.top, o.right - f.left, o.bottom - f.top };
    const RECT& in = e->inRel;
    const bool skipCorners = oRel.left + e->corner < oRel.right - e->corner;
    for (int y = 0; y < fh; y++) {
        DWORD* d = l->px + (SIZE_T)y * fw;
        const float* cRow = e->cov + (SIZE_T)y * fw;
        const DWORD* bRow = e->back + (SIZE_T)y * fw;
        const bool middle = y >= oRel.top + e->corner && y < oRel.bottom - e->corner && in.left < in.right;
        for (int x = 0; x < fw; x++) {
            if (middle && x == in.left) x = in.right;             // the content stays as it is
            else if (skipCorners && y >= in.top && y < in.bottom && x == oRel.left + e->corner) x = oRel.right - e->corner;
            const float cov = cRow[x];
            const DWORD bg = bRow[x];
            if (cov <= 0.f) {
                d[x] = bg;
            } else {
                const DWORD p = d[x];
                const unsigned a = (unsigned)(cov * 255.f + .5f) + (bg >> 24);
                const unsigned r = (unsigned)(((p >> 16) & 255) * cov + .5f) + ((bg >> 16) & 255);
                const unsigned g = (unsigned)(((p >> 8) & 255) * cov + .5f) + ((bg >> 8) & 255);
                const unsigned b = (unsigned)((p & 255) * cov + .5f) + (bg & 255);
                d[x] = (a > 255 ? 255u : a) << 24 | (r > 255 ? 255u : r) << 16 | (g > 255 ? 255u : g) << 8 | (b > 255 ? 255u : b);
            }
        }
    }
}

void LayerBlend(const Layer* l, DWORD* px, int stride, const RECT& r, int alpha, int dy)
{
    RECT f = l->full, u;
    OffsetRect(&f, 0, dy);
    if (!l->px || alpha <= 0 || !IntersectRect(&u, &f, &r)) return;
    const int fw = f.right - f.left;
    const __m128i zero = _mm_setzero_si128(), k = _mm_set1_epi16((short)alpha), full = _mm_set1_epi16(256);
    for (int y = u.top; y < u.bottom; y++) {
        const DWORD* s = l->px + (SIZE_T)(y - f.top) * fw + (u.left - f.left);
        DWORD* d = px + (SIZE_T)(y - r.top) * stride + (u.left - r.left);
        for (int n = u.right - u.left; n > 0; n--, s++, d++) {
            if (!*s) continue;
            if (alpha == 256 && *s >= 0xFF000000) {
                *d = *s & 0xFFFFFF;
                continue;
            }
            __m128i p = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)*s), zero);
            p = _mm_srli_epi16(_mm_mullo_epi16(p, k), 8);
            __m128i a = _mm_shufflelo_epi16(p, _MM_SHUFFLE(3, 3, 3, 3));
            a = _mm_sub_epi16(full, _mm_add_epi16(a, _mm_srli_epi16(a, 7)));   // 0..255 to 256..0
            const __m128i q = _mm_srli_epi16(_mm_mullo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)*d), zero), a), 8);
            *d = (DWORD)_mm_cvtsi128_si32(_mm_packus_epi16(_mm_add_epi16(p, q), zero)) & 0xFFFFFF;
        }
    }
}

void LayerFree(Layer* l)
{
    if (l->px) HeapFree(GetProcessHeap(), 0, l->px);
    if (l->plate) HeapFree(GetProcessHeap(), 0, l->plate);
    ZeroMemory(l, sizeof(*l));
}

void PanelShutdown()
{
    UiFree();
    EdgeCacheFree();
    if (g_mask) HeapFree(GetProcessHeap(), 0, g_mask);
    if (g_cells) HeapFree(GetProcessHeap(), 0, g_cells);
    g_mask = g_cells = nullptr;
    g_maskCap = g_cellCap = 0;
}
