#define _CRT_RAND_S
#include <stdlib.h>
#include <malloc.h>
#include <emmintrin.h>
#include "tools/effect.h"
#include "common/settings.h"

namespace {

struct Entry {
    const void* src;      // the source's Identity
    const void* owner;
    RECT r, area;
    POINT grid;
    int mode, strength;
    unsigned long long rev;
    DWORD* px;
    SIZE_T cap;          // pixels allocated
    unsigned stamp;      // last use, for eviction
    bool busy;           // its source's Read is running; a nested EffectGet must not take it
};

const int kEntries = 32;
Entry g_cache[kEntries];
unsigned g_clock;

// ---- the safe mosaic ----
//
// What is under it cannot be worked out again, because the picture holds almost nothing of it:
//   - a block's color is the median of an area at least as large as the box is high, not of the block. Behind text that
//     is the color of the background, whatever the text says and however long it is. A box drawn tightly around bold
//     text can hold more ink than background, so the pixels around the box count too, a little
//   - brightness is cut to 16 steps, color to 32
//   - every block then gets a random brightness offset, and the grid a random position
// The offsets hang on the place on the screen and on a random key this process makes once. So the overlay and the file
// agree, and two mosaics over the same place in one capture are equal: nothing to average.

unsigned long long g_key[2];

bool MosaicKey()
{
    if (g_key[0]) return true;
    unsigned* k = (unsigned*)g_key;   // rand_s is the system's cryptographic generator
    return !rand_s(&k[0]) && !rand_s(&k[1]) && !rand_s(&k[2]) && !rand_s(&k[3]) && (g_key[0] |= 1) != 0;
}

// SipHash-2-4 of two words: random to everyone without the key.
unsigned long long Random(unsigned long long a, unsigned long long b)
{
    unsigned long long v0 = g_key[0] ^ 0x736f6d6570736575ULL, v1 = g_key[1] ^ 0x646f72616e646f6dULL;
    unsigned long long v2 = g_key[0] ^ 0x6c7967656e657261ULL, v3 = g_key[1] ^ 0x7465646279746573ULL;
    auto rounds = [&](int n) {
        while (n--) {
            v0 += v1; v2 += v3; v1 = _rotl64(v1, 13) ^ v0; v3 = _rotl64(v3, 16) ^ v2; v0 = _rotl64(v0, 32);
            v2 += v1; v0 += v3; v1 = _rotl64(v1, 17) ^ v2; v3 = _rotl64(v3, 21) ^ v0; v2 = _rotl64(v2, 32);
        }
    };
    const unsigned long long words[] = { a, b, 16ULL << 56 };
    for (unsigned long long m : words) {
        v3 ^= m;
        rounds(2);
        v0 ^= m;
    }
    v2 ^= 0xFF;
    rounds(4);
    return v0 ^ v1 ^ v2 ^ v3;
}

const int kStep = 16, kTint = 8, kBins = 33;   // brightness 0..255; both color axes -128..127, centered on grey
const int kOffset = 20;                 // the largest random brightness offset

struct Counts {
    unsigned n[3][kBins];
};

int Median(const unsigned* n)
{
    unsigned all = 0, sum = 0;
    for (int i = 0; i < kBins; i++) all += n[i];
    int i = 0;
    while (i < kBins - 1 && (sum += n[i]) * 2 < all) i++;
    return i;
}

int FloorDiv(int a, int b) { return a / b - (a % b < 0); }

// src holds w * h pixels; the part in, which starts at gx, gy on the screen, becomes a mosaic in out (may be src when in
// is all of it).
bool Mosaic(const DWORD* src, int w, int h, const RECT& in, DWORD* out, int strength, int gx, int gy)
{
    if (!MosaicKey()) return false;
    const int block = strength + 4;
    const unsigned long long shift = Random((unsigned)block, ~0ULL);
    gx += (int)(shift % (unsigned)block) - in.left;
    gy += (int)((shift >> 32) % (unsigned)block) - in.top;
    const int bx0 = FloorDiv(gx, block), by0 = FloorDiv(gy, block);
    const int nx = FloorDiv(gx + w - 1, block) - bx0 + 1, ny = FloorDiv(gy + h - 1, block) - by0 + 1;
    const int iw = in.right - in.left, ih = in.bottom - in.top;
    const int side = ((iw < ih ? iw : ih) + block - 1) / block, reach = side > 3 ? side : 3;   // blocks each way

    HANDLE heap = GetProcessHeap();
    Counts* cell = (Counts*)HeapAlloc(heap, HEAP_ZERO_MEMORY, (SIZE_T)nx * (ny + 1) * sizeof(Counts));
    if (!cell) return false;
    for (int y = 0; y < h; y++) {
        const DWORD* row = src + (SIZE_T)y * w;
        const bool rowIn = y >= in.top && y < in.bottom;
        Counts* line = cell + (SIZE_T)(FloorDiv(gy + y, block) - by0) * nx;
        for (int x = 0; x < w; x++) {
            const int r = (row[x] >> 16) & 0xFF, g = (row[x] >> 8) & 0xFF, b = row[x] & 0xFF;
            Counts& c = line[(gx + x - bx0 * block) / block];
            const unsigned vote = rowIn && x >= in.left && x < in.right ? 4 : 1;
            c.n[0][(r + 2 * g + b) / 4 / kStep] += vote;
            c.n[1][((r - b) / 2 + 128 + kTint / 2) / kTint] += vote;
            c.n[2][((2 * g - r - b) / 4 + 128 + kTint / 2) / kTint] += vote;
        }
    }

    Counts* column = cell + (SIZE_T)nx * ny;   // the blocks of each column that are in reach of the current row
    auto add = [](Counts* to, const Counts* c, unsigned sign) {
        for (int i = 0; i < 3 * kBins; i++) to->n[0][i] += sign * c->n[0][i];
    };
    for (int j = 0; j < reach && j < ny; j++)
        for (int i = 0; i < nx; i++) add(&column[i], &cell[(SIZE_T)j * nx + i], 1);
    for (int j = 0; j < ny; j++) {
        for (int i = 0; i < nx; i++) {
            if (j + reach < ny) add(&column[i], &cell[(SIZE_T)(j + reach) * nx + i], 1);
            if (j - reach - 1 >= 0) add(&column[i], &cell[(SIZE_T)(j - reach - 1) * nx + i], ~0u);
        }
        Counts area = {};
        for (int i = 0; i < reach && i < nx; i++) add(&area, &column[i], 1);
        for (int i = 0; i < nx; i++) {
            if (i + reach < nx) add(&area, &column[i + reach], 1);
            if (i - reach - 1 >= 0) add(&area, &column[i - reach - 1], ~0u);
            const unsigned long long rnd = Random((unsigned)(bx0 + i) | (unsigned long long)(unsigned)(by0 + j) << 32, (unsigned)block);
            // Brightness is squeezed first, so an offset never runs into black or white, where it would be cut off.
            int v = Median(area.n[0]) * kStep + kStep / 2;
            v = kOffset + v * (255 - 2 * kOffset) / 255 + (int)(rnd % (2 * kOffset + 1)) - kOffset;
            const int co = Median(area.n[1]) * kTint - 128, cg = Median(area.n[2]) * kTint - 128;
            auto clamp = [](int n) { return (DWORD)(n < 0 ? 0 : n > 255 ? 255 : n); };
            const DWORD color = clamp(v - cg + co) << 16 | clamp(v + cg) << 8 | clamp(v - cg - co);
            const int left = (bx0 + i) * block - gx, top = (by0 + j) * block - gy;
            const int x0 = left > in.left ? left : in.left, x1 = left + block < in.right ? left + block : in.right;
            const int y0 = top > in.top ? top : in.top, y1 = top + block < in.bottom ? top + block : in.bottom;
            for (int y = y0; y < y1; y++)
                for (int x = x0; x < x1; x++) out[(SIZE_T)(y - in.top) * iw + (x - in.left)] = color;
        }
    }
    HeapFree(heap, 0, cell);
    return true;
}

// ---- the blur, for looks only ----

// One 32-bit lane per color.
inline __m128i Wide(DWORD c)
{
    const __m128i zero = _mm_setzero_si128();
    return _mm_unpacklo_epi16(_mm_unpacklo_epi8(_mm_cvtsi32_si128((int)c), zero), zero);
}

inline DWORD Average(__m128i sum, __m128 inv)
{
    const __m128i v = _mm_cvtps_epi32(_mm_mul_ps(_mm_cvtepi32_ps(sum), inv));
    return (DWORD)_mm_cvtsi128_si32(_mm_packus_epi16(_mm_packs_epi32(v, v), v));
}

// Three box passes each way. Pixels past an edge repeat the edge. The vertical pass keeps one sum per column and goes
// row by row, the order the pixels have in memory.
bool Blur(DWORD* px, int w, int h, int rad)
{
    const int keep = rad + 1;   // original rows a vertical pass still needs after it overwrote them
    const SIZE_T n = (SIZE_T)w * sizeof(DWORD);
    BYTE* mem = (BYTE*)_aligned_malloc((SIZE_T)w * sizeof(__m128i) + n * (keep + 2), 16);
    if (!mem) return false;
    __m128i* sums = (__m128i*)mem;
    DWORD *old = (DWORD*)(sums + w), *first = old + (SIZE_T)keep * w, *line = first + w;
    const __m128 inv = _mm_set1_ps(1.0f / (2 * rad + 1));
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++) {
            DWORD* row = px + (SIZE_T)y * w;
            auto at = [&](int i) { return Wide(line[i < 0 ? 0 : i >= w ? w - 1 : i]); };
            CopyMemory(line, row, n);
            __m128i sum = _mm_setzero_si128();
            for (int i = -rad; i <= rad; i++) sum = _mm_add_epi32(sum, at(i));
            for (int x = 0; x < w; x++) {
                row[x] = Average(sum, inv);
                sum = _mm_sub_epi32(_mm_add_epi32(sum, at(x + rad + 1)), at(x - rad));
            }
        }
        auto rowAt = [&](int y) { return px + (SIZE_T)(y >= h ? h - 1 : y) * w; };
        CopyMemory(first, px, n);
        CopyMemory(line, rowAt(h - 1), n);
        for (int x = 0; x < w; x++) {
            sums[x] = _mm_setzero_si128();
            for (int i = 0; i <= rad; i++) sums[x] = _mm_add_epi32(sums[x], Wide(i ? rowAt(i)[x] : first[x]));
            for (int i = 0; i < rad; i++) sums[x] = _mm_add_epi32(sums[x], Wide(first[x]));
        }
        for (int y = 0; y < h; y++) {
            DWORD* row = px + (SIZE_T)y * w;
            DWORD* mine = old + (SIZE_T)(y % keep) * w;
            CopyMemory(mine, row, n);
            const DWORD* add = y + rad + 1 < h ? rowAt(y + rad + 1) : line;   // line: the last row before this pass
            const DWORD* sub = y - rad > 0 ? old + (SIZE_T)((y - rad) % keep) * w : first;
            for (int x = 0; x < w; x++) {
                row[x] = Average(sums[x], inv);
                sums[x] = _mm_sub_epi32(_mm_add_epi32(sums[x], Wide(add[x])), Wide(sub[x]));
            }
        }
    }
    _aligned_free(mem);
    return true;
}

}   // namespace

bool EffectApply(DWORD* px, int w, int h, int mode, int strength, int gx, int gy)
{
    if (w <= 0 || h <= 0) return true;
    if (strength < 1) strength = 1;
    if (mode == BLUR_GAUSSIAN) return Blur(px, w, h, strength / 2 > 0 ? strength / 2 : 1);
    return Mosaic(px, w, h, RECT{ 0, 0, w, h }, px, strength, gx, gy);
}

// The box and the pixels around it that count for its colors.
static RECT AreaOf(const PixelSource* src, const RECT& r, int mode)
{
    RECT area = r, bounds = src->Bounds();
    if (mode != BLUR_MOSAIC) return area;
    int w = r.right - r.left, h = r.bottom - r.top, pad = (w < h ? w : h) / 2;
    if (pad > kMosaicMargin) pad = kMosaicMargin;
    InflateRect(&area, pad, pad);
    IntersectRect(&area, &area, &bounds);
    UnionRect(&area, &area, &r);
    return area;
}

// Reads area and works out r's pixels.
static bool Fill(const PixelSource* src, const RECT& r, const RECT& area, POINT grid, int mode, int strength, DWORD* out)
{
    int w = r.right - r.left, h = r.bottom - r.top, gx = r.left - grid.x, gy = r.top - grid.y;
    if (EqualRect(&area, &r)) {
        src->Read(r, out);
        return !src->Failed() && EffectApply(out, w, h, mode, strength, gx, gy);
    }
    int aw = area.right - area.left, ah = area.bottom - area.top;
    DWORD* px = (DWORD*)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)aw * ah * sizeof(DWORD));
    if (!px) return false;
    src->Read(area, px);
    const RECT in = { r.left - area.left, r.top - area.top, r.right - area.left, r.bottom - area.top };
    const bool ok = !src->Failed() && Mosaic(px, aw, ah, in, out, strength < 1 ? 1 : strength, gx, gy);
    HeapFree(GetProcessHeap(), 0, px);
    return ok;
}

const DWORD* EffectGet(const PixelSource* src, RECT r, POINT grid, int mode, int strength, const void* owner)
{
    int w = r.right - r.left, h = r.bottom - r.top;
    if (!src || w <= 0 || h <= 0) return nullptr;
    g_clock++;
    const void* id = src->Identity();
    unsigned long long rev = src->Revision();
    const RECT area = AreaOf(src, r, mode);
    Entry *slot = nullptr, *mine = nullptr;
    for (Entry& e : g_cache) {
        if (e.busy) continue;
        if (e.px && e.src == id && e.rev == rev && EqualRect(&e.r, &r) && EqualRect(&e.area, &area) && e.grid.x == grid.x &&
            e.grid.y == grid.y && e.mode == mode && e.strength == strength) {
            e.stamp = g_clock;
            return e.px;
        }
        if (owner && e.owner == owner && e.src == id) mine = &e;
        if (!slot || (slot->px && (!e.px || e.stamp < slot->stamp))) slot = &e;   // a free slot wins, else the oldest
    }
    if (!slot) return nullptr;   // every entry is filling a blur under this one
    if (mine) slot = mine;
    SIZE_T need = (SIZE_T)w * h;
    if (slot->cap < need) {
        if (slot->px) HeapFree(GetProcessHeap(), 0, slot->px);
        slot->px = (DWORD*)HeapAlloc(GetProcessHeap(), 0, need * sizeof(DWORD));
        slot->cap = slot->px ? need : 0;
        if (!slot->px) return nullptr;
    }
    slot->src = nullptr;   // not a valid result until it is filled; after a failure the buffer stays for reuse
    slot->busy = true;
    const bool ok = Fill(src, r, area, grid, mode, strength, slot->px);
    slot->busy = false;
    if (!ok) return nullptr;
    slot->src = id;
    slot->owner = owner;
    slot->rev = rev;
    slot->r = r;
    slot->area = area;
    slot->grid = grid;
    slot->mode = mode;
    slot->strength = strength;
    slot->stamp = g_clock;
    return slot->px;
}

void EffectReset()
{
    for (Entry& e : g_cache) {
        if (e.px) HeapFree(GetProcessHeap(), 0, e.px);
        ZeroMemory(&e, sizeof(e));
    }
}
