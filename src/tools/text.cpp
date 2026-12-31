// Text: click to place, type, Enter or a click elsewhere commits (the overlay decides).
// Shift+Enter starts a new line. Font family, size, bold, italic and underline come from
// the shape (the text format bar); an empty face means [annotation] font.
//
// DirectWrite lays the text out and makes the coverage of its letters, which then goes through the canvas like any
// other shape: smooth on every ground, and the same on screen and in the file. It loads with the first text.
#include "tools/tool.h"
#include <dwrite_2.h>
#include <math.h>

template <class T> static void Release(T*& p)
{
    if (p) { p->Release(); p = nullptr; }
}

static const float kRoom = 100000.0f;   // lines break only where the user breaks them

// A laid out text and its pixels, both relative to the anchor.
struct Block {
    int px;
    wchar_t face[LF_FACESIZE];
    bool bold, italic, underline;
    wchar_t* text;
    int len;
    IDWriteTextLayout* layout;
    RECT ink;            // what the buffers cover, the shadow included; empty until they are made
    BYTE* letters;       // coverage in the shape's color
    BYTE* shadow;
    BYTE* emoji;         // coverage of the glyphs that bring their own colors, null when there are none
    DWORD* emojiColor;
    unsigned stamp;      // last use
};

static wchar_t g_face[64] = L"Segoe UI";
static IDWriteFactory2* g_dw;
static IDWriteTypography* g_plain;
static IDWriteTextFormat* g_fmtCache;
static wchar_t g_fmtFace[LF_FACESIZE];
static int g_fmtPx;
static bool g_fmtBold, g_fmtItalic;
static Block g_blocks[8];
static unsigned g_clock;

static void* Alloc(SIZE_T bytes) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, bytes); }
static void Free(void* p) { if (p) HeapFree(GetProcessHeap(), 0, p); }

static void BlockFree(Block* b)
{
    Release(b->layout);
    Free(b->text);
    Free(b->letters);
    Free(b->shadow);
    Free(b->emoji);
    Free(b->emojiColor);
    ZeroMemory(b, sizeof(*b));
}

void TextInit(const wchar_t* face)
{
    lstrcpynW(g_face, face && *face ? face : L"Segoe UI", 64);
}

void TextShutdown()
{
    for (Block& b : g_blocks) BlockFree(&b);
    Release(g_fmtCache);
    g_fmtFace[0] = 0;
    Release(g_plain);
    Release(g_dw);
}

// ---- layout ----

// The font lists of Windows and of LiteSnip have GDI's names, where "Segoe UI Semibold" is a family of its own.
// DirectWrite says which of its families and weights that is.
static HRESULT MakeFormat(const wchar_t* face, int px, bool bold, bool italic, IDWriteTextFormat** out)
{
    LOGFONTW lf = {};
    lf.lfHeight = -px;
    lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
    lf.lfItalic = italic;
    lf.lfCharSet = DEFAULT_CHARSET;
    lstrcpynW(lf.lfFaceName, face, LF_FACESIZE);
    IDWriteGdiInterop* gdi = nullptr;
    IDWriteFont* font = nullptr;
    IDWriteFontFamily* family = nullptr;
    IDWriteLocalizedStrings* names = nullptr;
    wchar_t name[128];
    HRESULT hr = g_dw->GetGdiInterop(&gdi);
    if (SUCCEEDED(hr)) hr = gdi->CreateFontFromLOGFONT(&lf, &font);
    if (SUCCEEDED(hr)) hr = font->GetFontFamily(&family);
    if (SUCCEEDED(hr)) hr = family->GetFamilyNames(&names);
    if (SUCCEEDED(hr)) hr = names->GetString(0, name, ARRAYSIZE(name));
    if (SUCCEEDED(hr))
        hr = g_dw->CreateTextFormat(name, nullptr, font->GetWeight(), font->GetStyle(), font->GetStretch(), (float)px, L"", out);
    Release(names);
    Release(family);
    Release(font);
    Release(gdi);
    return hr;
}

static HRESULT MakeLayout(Block* b)
{
    HRESULT hr = g_dw ? S_OK
                      : DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2), (IUnknown**)&g_dw);
    if (FAILED(hr)) return hr;
    const DWRITE_TEXT_RANGE all = { 0, (UINT32)b->len };
    if (!g_fmtCache || g_fmtPx != b->px || g_fmtBold != b->bold || g_fmtItalic != b->italic || lstrcmpiW(g_fmtFace, b->face)) {
        Release(g_fmtCache);
        const wchar_t* const faces[] = { b->face, g_face, L"Segoe UI" };   // a font can be gone since it was picked
        hr = E_FAIL;
        for (int i = 0; i < 3 && FAILED(hr); i++) hr = MakeFormat(faces[i], b->px, b->bold, b->italic, &g_fmtCache);
        if (SUCCEEDED(hr)) hr = g_fmtCache->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (SUCCEEDED(hr)) {
            lstrcpynW(g_fmtFace, b->face, LF_FACESIZE);
            g_fmtPx = b->px;
            g_fmtBold = b->bold;
            g_fmtItalic = b->italic;
        } else {
            Release(g_fmtCache);
            return hr;
        }
    }
    hr = g_dw->CreateTextLayout(b->text, (UINT32)b->len, g_fmtCache, kRoom, kRoom, &b->layout);
    // No joined letters like Calibri's "tti": the caret could not go between them. Naming any feature turns off the ones
    // that are on by default, so kerning and contextual shapes are named too.
    if (SUCCEEDED(hr) && !g_plain) {
        hr = g_dw->CreateTypography(&g_plain);
        if (SUCCEEDED(hr)) hr = g_plain->AddFontFeature({ DWRITE_FONT_FEATURE_TAG_STANDARD_LIGATURES, 0 });
        if (SUCCEEDED(hr)) hr = g_plain->AddFontFeature({ DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_LIGATURES, 0 });
        if (SUCCEEDED(hr)) hr = g_plain->AddFontFeature({ DWRITE_FONT_FEATURE_TAG_KERNING, 1 });
        if (SUCCEEDED(hr)) hr = g_plain->AddFontFeature({ DWRITE_FONT_FEATURE_TAG_CONTEXTUAL_ALTERNATES, 1 });
        if (FAILED(hr)) Release(g_plain);
    }
    if (SUCCEEDED(hr) && g_plain) hr = b->layout->SetTypography(g_plain, all);
    if (SUCCEEDED(hr) && b->underline) hr = b->layout->SetUnderline(TRUE, all);
    return hr;
}

// The laid out text of s. Null when DirectWrite or memory fails.
static Block* BlockFor(const Shape* s)
{
    const wchar_t* face = s->face[0] ? s->face : g_face;
    Block* slot = &g_blocks[0];
    g_clock++;
    for (Block& b : g_blocks) {
        if (b.layout && b.px == s->fontPx && b.bold == s->bold && b.italic == s->italic && b.underline == s->underline &&
            b.len == s->len && !memcmp(b.text, s->text, (SIZE_T)s->len * sizeof(wchar_t)) && !lstrcmpiW(b.face, face)) {
            b.stamp = g_clock;
            return &b;
        }
        if (b.stamp < slot->stamp) slot = &b;
    }
    BlockFree(slot);
    slot->text = (wchar_t*)Alloc((SIZE_T)(s->len + 1) * sizeof(wchar_t));
    if (!slot->text) return nullptr;
    if (s->len) CopyMemory(slot->text, s->text, (SIZE_T)s->len * sizeof(wchar_t));
    slot->len = s->len;
    slot->px = s->fontPx;
    lstrcpynW(slot->face, face, LF_FACESIZE);
    slot->bold = s->bold;
    slot->italic = s->italic;
    slot->underline = s->underline;
    if (FAILED(MakeLayout(slot))) {
        BlockFree(slot);
        return nullptr;
    }
    slot->stamp = g_clock;
    return slot;
}

// The text box at the anchor. Empty text still has one line height, for the caret.
static RECT TextBox(const Shape* s)
{
    const POINT a = s->pts[0];
    RECT r = { a.x, a.y, a.x + 1, a.y + s->fontPx };
    const Block* b = BlockFor(s);
    DWRITE_TEXT_METRICS m;
    if (!b || FAILED(b->layout->GetMetrics(&m))) return r;
    r.right = a.x + (int)fmaxf(ceilf(m.widthIncludingTrailingWhitespace), 1.0f);
    r.bottom = a.y + (int)ceilf(m.height);
    return r;
}

RECT TextCaretRect(const Shape* s, int at)
{
    const POINT a = s->pts[0];
    RECT r = { a.x, a.y, a.x, a.y + s->fontPx };
    const Block* b = BlockFor(s);
    DWRITE_HIT_TEST_METRICS m;
    float x, y;
    if (b && SUCCEEDED(b->layout->HitTestTextPosition((UINT32)(at < 0 ? s->len : at), FALSE, &x, &y, &m)))
        r = { a.x + (int)floorf(x + 0.5f), a.y + (int)floorf(m.top), 0, a.y + (int)ceilf(m.top + m.height) };
    r.right = r.left + s->fontPx / 16 + 1;
    return r;
}

int TextHit(const Shape* s, POINT p)
{
    const Block* b = BlockFor(s);
    BOOL trailing, inside;
    DWRITE_HIT_TEST_METRICS m;
    if (!b || FAILED(b->layout->HitTestPoint((float)(p.x - s->pts[0].x), (float)(p.y - s->pts[0].y), &trailing, &inside, &m)))
        return s->len;
    const int at = (int)m.textPosition;
    if (at >= s->len) return s->len;
    // Behind a line is before its line break, not after it.
    return trailing && s->text[at] != L'\n' ? at + (int)m.length : at;
}

int TextStep(const Shape* s, int at, int dir)
{
    const Block* b = BlockFor(s);
    UINT32 n = 0;
    if (b) b->layout->GetClusterMetrics(nullptr, 0, &n);
    DWRITE_CLUSTER_METRICS* m = n ? (DWRITE_CLUSTER_METRICS*)Alloc(n * sizeof(*m)) : nullptr;
    int start = 0, end = dir < 0 ? 0 : s->len;
    if (m && SUCCEEDED(b->layout->GetClusterMetrics(m, n, &n)))
        for (UINT32 i = 0; i < n; start += m[i++].length) {
            if (dir < 0 && start < at) end = start;
            if (dir > 0 && start > at) {
                end = start;
                break;
            }
        }
    Free(m);
    return end;
}

// ---- pixels ----

// Collects what the layout draws in the buffers of a block.
class Painter : public IDWriteTextRenderer {
public:
    Block* b;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override
    {
        const bool known = id == __uuidof(IUnknown) || id == __uuidof(IDWritePixelSnapping) || id == __uuidof(IDWriteTextRenderer);
        *out = known ? this : nullptr;
        return known ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }   // lives on the stack of its only user
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* off) override { *off = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* m) override { *m = { 1, 0, 0, 1, 0, 0 }; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* v) override { *v = 1; return S_OK; }

    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN* run,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION* desc, IUnknown*) override
    {
        IDWriteColorGlyphRunEnumerator* layers = nullptr;
        HRESULT hr = g_dw->TranslateColorGlyphRun(x, y, run, desc, mode, nullptr, 0, &layers);
        if (hr == DWRITE_E_NOCOLOR) return Glyphs(run, x, y, mode, nullptr);
        BOOL more = FALSE;
        while (SUCCEEDED(hr) && SUCCEEDED(hr = layers->MoveNext(&more)) && more) {
            const DWRITE_COLOR_GLYPH_RUN* c;
            hr = layers->GetCurrentRun(&c);
            // Palette entry 0xFFFF is the color of the text.
            if (SUCCEEDED(hr))
                hr = Glyphs(&c->glyphRun, c->baselineOriginX, c->baselineOriginY, mode, c->paletteIndex == 0xFFFF ? nullptr : &c->runColor);
        }
        ::Release(layers);
        return hr;
    }

    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT x, FLOAT y, const DWRITE_UNDERLINE* u, IUnknown*) override
    {
        const float thick = fmaxf(floorf(u->thickness + 0.5f), 1.0f), top = floorf(y + u->offset + 0.5f);
        const RECT r = { (LONG)floorf(x + 0.5f), (LONG)top, (LONG)floorf(x + u->width + 0.5f), (LONG)(top + thick) };
        for (int py = r.top; py < r.bottom; py++)
            for (int px = r.left; px < r.right; px++)
                if (const POINT p = { px, py }; PtInRect(&b->ink, p)) b->letters[Index(px, py)] = 255;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return S_OK; }

private:
    SIZE_T Index(int x, int y) const { return (SIZE_T)(y - b->ink.top) * (b->ink.right - b->ink.left) + (x - b->ink.left); }

    // color: null for the color of the text.
    HRESULT Glyphs(const DWRITE_GLYPH_RUN* run, float x, float y, DWRITE_MEASURING_MODE mode, const DWRITE_COLOR_F* color)
    {
        IDWriteGlyphRunAnalysis* a = nullptr;
        RECT r = {}, in;
        BYTE* cov = nullptr;
        HRESULT hr = g_dw->CreateGlyphRunAnalysis(run, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC, mode, DWRITE_GRID_FIT_MODE_DEFAULT,
                                                  DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE, x, y, &a);
        if (SUCCEEDED(hr)) hr = a->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &r);
        const SIZE_T w = r.right - r.left, n = w * (r.bottom - r.top);
        if (SUCCEEDED(hr) && n) {
            cov = (BYTE*)Alloc(n);
            hr = cov ? a->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &r, cov, (UINT32)n) : E_OUTOFMEMORY;
        }
        if (SUCCEEDED(hr) && color && !b->emoji) {
            const SIZE_T all = (SIZE_T)(b->ink.right - b->ink.left) * (b->ink.bottom - b->ink.top);
            b->emoji = (BYTE*)Alloc(all);
            b->emojiColor = (DWORD*)Alloc(all * sizeof(DWORD));
            if (!b->emoji || !b->emojiColor) hr = E_OUTOFMEMORY;
        }
        if (SUCCEEDED(hr) && n && IntersectRect(&in, &r, &b->ink))
            for (int py = in.top; py < in.bottom; py++)
                for (int px = in.left; px < in.right; px++) {
                    const BYTE v = cov[(SIZE_T)(py - r.top) * w + (px - r.left)];
                    if (!v) continue;
                    const SIZE_T i = Index(px, py);
                    if (color) Over(i, v / 255.0f * color->a, *color);
                    else if (v > b->letters[i]) b->letters[i] = v;
                }
        Free(cov);
        ::Release(a);
        return hr;
    }

    // Puts one layer of an emoji over the ones below it.
    void Over(SIZE_T i, float a, const DWRITE_COLOR_F& top)
    {
        const float below = b->emoji[i] / 255.0f * (1 - a), all = a + below;
        const DWORD old = b->emojiColor[i];
        auto mix = [&](float t, int shift) {
            return (DWORD)((t * 255.0f * a + (float)(old >> shift & 0xFF) * below) / all + 0.5f) << shift;
        };
        if (all <= 0) return;
        b->emojiColor[i] = mix(top.r, 16) | mix(top.g, 8) | mix(top.b, 0);
        b->emoji[i] = (BYTE)(all * 255.0f + 0.5f);
    }
};

// Three box passes each way over single bytes.
static bool Soften(BYTE* px, int w, int h, int rad)
{
    const int longest = w > h ? w : h;
    BYTE* line = (BYTE*)Alloc((SIZE_T)longest);
    if (!line) return false;
    for (int pass = 0; pass < 6; pass++) {
        const bool across = pass % 2 == 0;
        const int lines = across ? h : w, n = across ? w : h, step = across ? 1 : w;
        for (int l = 0; l < lines; l++) {
            BYTE* p = px + (across ? (SIZE_T)l * w : (SIZE_T)l);
            for (int i = 0; i < n; i++) line[i] = p[(SIZE_T)i * step];
            int sum = 0;
            for (int i = 0; i < rad && i < n; i++) sum += line[i];
            for (int i = 0; i < n; i++) {
                if (i + rad < n) sum += line[i + rad];
                if (i - rad > 0) sum -= line[i - rad - 1];
                p[(SIZE_T)i * step] = (BYTE)(sum / (2 * rad + 1));
            }
        }
    }
    Free(line);
    return true;
}

static bool MakePixels(Block* b)
{
    DWRITE_OVERHANG_METRICS o;
    if (FAILED(b->layout->GetOverhangMetrics(&o))) return false;
    const int pad = kShadowReach + 2;
    const RECT ink = { (LONG)floorf(-o.left) - pad, (LONG)floorf(-o.top) - pad, (LONG)ceilf(kRoom + o.right) + pad,
                       (LONG)ceilf(kRoom + o.bottom) + pad + b->px / 4 };   // the overhang leaves out the underline
    const int w = ink.right - ink.left, h = ink.bottom - ink.top;
    if (w <= 2 * pad || h <= 2 * pad) return true;   // only spaces
    const SIZE_T n = (SIZE_T)w * h;
    b->ink = ink;
    b->letters = (BYTE*)Alloc(n);
    b->shadow = (BYTE*)Alloc(n);
    Painter p;
    p.b = b;
    bool ok = b->letters && b->shadow && SUCCEEDED(b->layout->Draw(nullptr, &p, 0, 0));
    if (ok) {
        for (SIZE_T i = 0; i < n; i++) b->shadow[i] = b->emoji && b->emoji[i] > b->letters[i] ? b->emoji[i] : b->letters[i];
        ok = Soften(b->shadow, w, h, b->px < 40 ? 1 : 2);
        for (SIZE_T i = 0; i < n; i++) b->shadow[i] = b->shadow[i] < 128 ? (BYTE)(b->shadow[i] * 2) : 255;   // thin letters blur to little
    }
    if (!ok) SetRectEmpty(&b->ink);
    return ok;
}

class TextTool : public ITool {
public:
    int Id() const override { return TOOL_TEXT; }
    const wchar_t* Name() const override { return L"Text"; }
    wchar_t Key() const override { return L'T'; }
    bool TakesText() const override { return true; }

    void Begin(Shape* s, POINT p) const override
    {
        // The click lands in the middle of the first line.
        ShapeAddPoint(s, POINT{ p.x, p.y - s->fontPx * 2 / 3 });
    }

    void Drag(Shape*, POINT) const override {}
    bool End(Shape*) const override { return true; }

    void Draw(const Shape* s, Canvas* c) const override
    {
        if (!s->len) return;
        Block* b = BlockFor(s);
        if (!b || (IsRectEmpty(&b->ink) && !MakePixels(b))) {
            c->failed = true;
            return;
        }
        if (IsRectEmpty(&b->ink)) return;
        RECT r = b->ink, low;
        OffsetRect(&r, s->pts[0].x, s->pts[0].y);
        low = r;
        OffsetRect(&low, 0, 1);
        CanvasMask(c, b->shadow, low);
        CanvasFill(c, ShadowColor(s->color), kShadowAlpha);
        CanvasMask(c, b->letters, r);
        CanvasFill(c, s->color);
        if (!b->emoji) return;
        CanvasMask(c, b->emoji, r);
        CanvasFillImage(c, b->emojiColor, r);
    }

    RECT Bounds(const Shape* s) const override
    {
        RECT r = TextBox(s);
        // Room for the caret, the shadow, and letters that lean or reach out of their line.
        InflateRect(&r, kShadowReach + s->fontPx / 4 + 2, kShadowReach + s->fontPx / 4 + 2);
        return r;
    }

    bool HitTest(const Shape* s, POINT p, int tol) const override
    {
        RECT r = TextBox(s);
        InflateRect(&r, tol, tol);
        return PtInRect(&r, p) != FALSE;
    }
};

static const TextTool kText;
extern const ITool* const kTextTool = &kText;