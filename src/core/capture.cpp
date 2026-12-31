#include "core/capture.h"
#include <emmintrin.h>
#include <shellscalingapi.h>
#include "core/hdr.h"

#define LITESHOT_CAPTURE_MUTEX L"Local\\LiteShotCapture"

bool ImageAlloc(Image* img, int w, int h)
{
    img->w = img->h = 0;
    img->px = nullptr;
    img->dib = nullptr;
    if (w <= 0 || h <= 0) return false;
    // VirtualAlloc gives zeroed pages and returns them to Windows on free.
    img->px = (DWORD*)VirtualAlloc(nullptr, (SIZE_T)w * h * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!img->px) return false;
    img->w = w;
    img->h = h;
    return true;
}

void ImageFree(Image* img)
{
    if (img->dib) DeleteObject(img->dib);
    else if (img->px) VirtualFree(img->px, 0, MEM_RELEASE);
    img->px = nullptr;
    img->dib = nullptr;
    img->w = img->h = 0;
}

void FramesFree(MonitorFrame* frames, int count)
{
    for (int i = 0; i < count; i++) ImageFree(&frames[i].img);
}

HANDLE CaptureLock()
{
    HANDLE lock = CreateMutexW(nullptr, FALSE, LITESHOT_CAPTURE_MUTEX);
    if (lock && GetLastError() == ERROR_ALREADY_EXISTS) {   // Lited looks whether it exists, too
        CloseHandle(lock);
        return nullptr;
    }
    return lock;
}

void CaptureUnlock(HANDLE lock)
{
    CloseHandle(lock);
}

// ---- grab ----

struct EnumCtx {
    MonitorFrame* out;
    int max;
    int count;
    DISPLAYCONFIG_PATH_INFO paths[kMaxMonitors];
    UINT32 pathCount;
};

// How bright SDR white is on a monitor that shows HDR now (1 = 80 nits), 0 for every other monitor.
static float HdrWhite(const EnumCtx* c, const wchar_t* device)
{
    for (UINT32 i = 0; i < c->pathCount; i++) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME src = {};
        src.header = { DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(src), c->paths[i].sourceInfo.adapterId,
                       c->paths[i].sourceInfo.id };
        if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS || lstrcmpiW(src.viewGdiDeviceName, device)) continue;
        const LUID adapter = c->paths[i].targetInfo.adapterId;
        const UINT32 id = c->paths[i].targetInfo.id;
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO color = {};
        color.header = { DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, sizeof(color), adapter, id };
        // Enabled with "wide color enforced" is automatic color management, which GDI reads correctly.
        if (DisplayConfigGetDeviceInfo(&color.header) != ERROR_SUCCESS || !color.advancedColorEnabled || color.wideColorEnforced)
            return 0;
        DISPLAYCONFIG_SDR_WHITE_LEVEL white = {};
        white.header = { DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, sizeof(white), adapter, id };
        const bool known = DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS && white.SDRWhiteLevel > 0;
        return known ? white.SDRWhiteLevel / 1000.0f : 2.5f;   // 200 nits, about Windows' own default
    }
    return 0;
}

static BOOL CALLBACK EnumMon(HMONITOR mon, HDC, LPRECT rc, LPARAM lp)
{
    EnumCtx* c = (EnumCtx*)lp;
    if (c->count >= c->max) return FALSE;
    MonitorFrame& f = c->out[c->count++];
    ZeroMemory(&f, sizeof(f));
    f.rc = *rc;
    f.mon = mon;
    UINT dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &f.dpi, &dy))) f.dpi = 96;
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        f.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        f.hdrWhite = HdrWhite(c, mi.szDevice);
    }
    return TRUE;
}

static void DrawCursor(HDC mem, const RECT& rc)
{
    CURSORINFO ci = { sizeof(ci) };
    if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !ci.hCursor) return;
    if (ci.ptScreenPos.x < rc.left || ci.ptScreenPos.x >= rc.right ||
        ci.ptScreenPos.y < rc.top || ci.ptScreenPos.y >= rc.bottom) return;
    ICONINFO ii;
    if (!GetIconInfo(ci.hCursor, &ii)) return;
    DrawIconEx(mem, ci.ptScreenPos.x - (int)ii.xHotspot - rc.left, ci.ptScreenPos.y - (int)ii.yHotspot - rc.top,
               ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
}

static bool Before(const MonitorFrame& a, const MonitorFrame& b)
{
    if (a.primary != b.primary) return a.primary;
    if (a.rc.left != b.rc.left) return a.rc.left < b.rc.left;
    return a.rc.top < b.rc.top;
}

static void SortMonitors(MonitorFrame* f, int n)
{
    for (int i = 1; i < n; i++)   // insertion sort: at most 16 entries
        for (int j = i; j > 0 && Before(f[j], f[j - 1]); j--) {
            MonitorFrame t = f[j];
            f[j] = f[j - 1];
            f[j - 1] = t;
        }
}

static bool Grab(MonitorFrame* f, bool includeCursor, HDC screen, HDC mem)
{
    int w = f->rc.right - f->rc.left, h = f->rc.bottom - f->rc.top;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;   // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP dib = mem ? CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    bool ok = false;
    if (dib) {
        HGDIOBJ old = SelectObject(mem, dib);
        // GDI cannot read HDR: it returns a washed-out picture. It is still better than none when the HDR way fails.
        ok = f->hdrWhite > 0 && HdrGrab(f->mon, f->hdrWhite, (DWORD*)bits, w, h);
        // CAPTUREBLT includes layered windows (tooltips, menus, some app overlays).
        if (!ok) ok = BitBlt(mem, 0, 0, w, h, screen, f->rc.left, f->rc.top, SRCCOPY | CAPTUREBLT) != FALSE;
        if (ok && includeCursor) DrawCursor(mem, f->rc);
        SelectObject(mem, old);
    }
    if (!ok) {
        if (dib) DeleteObject(dib);
        return false;
    }
    f->img.w = w;
    f->img.h = h;
    f->img.dib = dib;
    f->img.px = (DWORD*)bits;
    return true;
}

struct Capture {
    MonitorFrame* frames;
    int count, first;
    bool includeCursor;
    HANDLE firstDone, thread;
};
static Capture g_capture;

static DWORD WINAPI GrabThread(void*)
{
    const Capture& c = g_capture;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    HDC screen = GetDC(nullptr);
    HDC mem = screen ? CreateCompatibleDC(screen) : nullptr;
    Grab(&c.frames[c.first], c.includeCursor, screen, mem);
    GdiFlush();
    SetEvent(c.firstDone);
    for (int i = 0; i < c.count; i++)
        if (i != c.first) Grab(&c.frames[i], c.includeCursor, screen, mem);
    GdiFlush();
    if (mem) DeleteDC(mem);
    if (screen) ReleaseDC(nullptr, screen);
    return 0;
}

int CaptureStart(MonitorFrame* frames, int max, bool includeCursor, int* first)
{
    EnumCtx ctx = { frames, max, 0, {}, 0 };
    DISPLAYCONFIG_MODE_INFO modes[kMaxMonitors * 4];
    UINT32 np = ARRAYSIZE(ctx.paths), nm = ARRAYSIZE(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, ctx.paths, &nm, modes, nullptr) == ERROR_SUCCESS) ctx.pathCount = np;
    EnumDisplayMonitors(nullptr, nullptr, EnumMon, (LPARAM)&ctx);
    SortMonitors(frames, ctx.count);
    *first = 0;
    POINT p;
    if (GetCursorPos(&p))
        for (int i = 0; i < ctx.count; i++)
            if (PtInRect(&frames[i].rc, p)) *first = i;
    if (!ctx.count) return 0;
    g_capture = { frames, ctx.count, *first, includeCursor, CreateEventW(nullptr, TRUE, FALSE, nullptr), nullptr };
    if (!g_capture.firstDone) return 0;
    g_capture.thread = CreateThread(nullptr, 0, GrabThread, nullptr, 0, nullptr);
    return g_capture.thread ? ctx.count : 0;
}

bool CaptureWaitFirst()
{
    WaitForSingleObject(g_capture.firstDone, INFINITE);
    return g_capture.frames[g_capture.first].img.px != nullptr;
}

HANDLE CaptureOthers()
{
    return g_capture.thread;
}

void CaptureCleanup()
{
    if (g_capture.thread) {
        WaitForSingleObject(g_capture.thread, INFINITE);
        CloseHandle(g_capture.thread);
        g_capture.thread = nullptr;
    }
    if (g_capture.firstDone) {
        CloseHandle(g_capture.firstDone);
        g_capture.firstDone = nullptr;
    }
}

// ---- crop ----

bool FramesCrop(const MonitorFrame* frames, int count, RECT r, Image* out)
{
    if (!ImageAlloc(out, r.right - r.left, r.bottom - r.top)) return false;
    size_t n = (size_t)out->w * out->h, covered = 0;
    for (int i = 0; i < count; i++) {
        const MonitorFrame& f = frames[i];
        RECT part;
        if (!f.img.px || !IntersectRect(&part, &r, &f.rc)) continue;
        int w = part.right - part.left;
        covered += (size_t)w * (part.bottom - part.top);
        const __m128i opaque = _mm_set1_epi32((int)0xFF000000u);
        for (int y = part.top; y < part.bottom; y++) {
            const DWORD* src = f.img.px + (size_t)(y - f.rc.top) * f.img.w + (part.left - f.rc.left);
            DWORD* dst = out->px + (size_t)(y - r.top) * out->w + (part.left - r.left);
            int x = 0;
            for (; x + 4 <= w; x += 4)
                _mm_storeu_si128((__m128i*)(dst + x), _mm_or_si128(_mm_loadu_si128((const __m128i*)(src + x)), opaque));
            for (; x < w; x++) dst[x] = src[x] | 0xFF000000u;
        }
    }
    if (covered < n)
        for (size_t i = 0; i < n; i++) out->px[i] |= 0xFF000000u;
    return true;
}

int FramesBestMonitor(const MonitorFrame* frames, int count, RECT r)
{
    int best = 0;
    long long bestArea = -1;
    for (int i = 0; i < count; i++) {
        RECT part;
        long long area = 0;
        if (IntersectRect(&part, &r, &frames[i].rc))
            area = (long long)(part.right - part.left) * (part.bottom - part.top);
        if (area > bestArea) { bestArea = area; best = i; }
    }
    return best + 1;
}
