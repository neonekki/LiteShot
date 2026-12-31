#include "core/export.h"
#include <wincodec.h>
#include <ocidl.h>
#include <emmintrin.h>
#include <math.h>
#include "common/settings.h"
#include "core/filename.h"

template <class T> static void Release(T*& p)
{
    if (p) { p->Release(); p = nullptr; }
}

// Zero-copy IWICBitmapSource wrapper over Image::px: eliminates 33 MB CreateBitmapFromMemory copies on 4K images.
class ImageSource final : public IWICBitmapSource {
    const Image* m_img;
    WICPixelFormatGUID m_pf;
public:
    ImageSource(const Image* img, const WICPixelFormatGUID& pf) : m_img(img), m_pf(pf) {}
    HRESULT __stdcall QueryInterface(REFIID id, void** out) override
    {
        if (id == __uuidof(IUnknown) || id == __uuidof(IWICBitmapSource)) { *out = this; return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG __stdcall AddRef() override { return 1; }
    ULONG __stdcall Release() override { return 1; }
    HRESULT __stdcall GetSize(UINT* w, UINT* h) override { *w = (UINT)m_img->w; *h = (UINT)m_img->h; return S_OK; }
    HRESULT __stdcall GetPixelFormat(WICPixelFormatGUID* pf) override { *pf = m_pf; return S_OK; }
    HRESULT __stdcall GetResolution(double* dx, double* dy) override { *dx = *dy = 96.0; return S_OK; }
    HRESULT __stdcall CopyPalette(IWICPalette*) override { return WINCODEC_ERR_PALETTEUNAVAILABLE; }
    HRESULT __stdcall CopyPixels(const WICRect* rc, UINT stride, UINT size, BYTE* buf) override
    {
        WICRect full = { 0, 0, m_img->w, m_img->h };
        const WICRect& r = rc ? *rc : full;
        if (r.X < 0 || r.Y < 0 || r.Width <= 0 || r.Height <= 0 || r.X + r.Width > m_img->w || r.Y + r.Height > m_img->h)
            return E_INVALIDARG;
        const UINT rowBytes = (UINT)r.Width * 4;
        if (stride < rowBytes || (SIZE_T)stride * (r.Height - 1) + rowBytes > size) return E_INVALIDARG;
        for (int y = 0; y < r.Height; y++)
            CopyMemory(buf + (SIZE_T)y * stride, m_img->px + (SIZE_T)(r.Y + y) * m_img->w + r.X, rowBytes);
        return S_OK;
    }
};

// ---- encoding (WIC) ----

static HRESULT SetJpegQuality(IPropertyBag2* props, int quality)
{
    PROPBAG2 opt = {};
    opt.pstrName = (LPOLESTR)L"ImageQuality";
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_R4;
    v.fltVal = quality / 100.0f;
    return props->Write(1, &opt, &v);
}

static HRESULT Encode(const Image* img, int format, int jpegQuality, bool alpha, EncodedImage* out)
{
    out->mem = nullptr;
    out->size = 0;
    IWICImagingFactory* f = nullptr;
    IWICFormatConverter* conv = nullptr;
    IStream* stream = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;
    const GUID& container = format == FORMAT_JPG ? GUID_ContainerFormatJpeg
                          : format == FORMAT_BMP ? GUID_ContainerFormatBmp : GUID_ContainerFormatPng;
    // 24-bit output for every format: the screen has no alpha, and all three encoders take it.
    WICPixelFormatGUID pf = alpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
    ImageSource src(img, alpha ? pf : GUID_WICPixelFormat32bppBGR);
    STATSTG st = {};

    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    if (SUCCEEDED(hr)) hr = CreateStreamOnHGlobal(nullptr, FALSE, &stream);
    if (SUCCEEDED(hr)) hr = f->CreateEncoder(container, nullptr, &enc);
    if (SUCCEEDED(hr)) hr = enc->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = enc->CreateNewFrame(&frame, &props);
    if (SUCCEEDED(hr) && format == FORMAT_JPG) hr = SetJpegQuality(props, jpegQuality);
    if (SUCCEEDED(hr)) hr = frame->Initialize(props);
    if (SUCCEEDED(hr)) hr = frame->SetSize((UINT)img->w, (UINT)img->h);
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&pf);
    if (SUCCEEDED(hr)) hr = f->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr))
        hr = conv->Initialize(&src, pf, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    if (SUCCEEDED(hr)) hr = frame->WriteSource(conv, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = enc->Commit();
    if (SUCCEEDED(hr)) hr = stream->Stat(&st, STATFLAG_NONAME);
    if (SUCCEEDED(hr)) hr = GetHGlobalFromStream(stream, &out->mem);
    if (SUCCEEDED(hr)) {
        out->size = (SIZE_T)st.cbSize.QuadPart;
    } else if (stream) {
        HGLOBAL h = nullptr;
        if (SUCCEEDED(GetHGlobalFromStream(stream, &h)) && h) GlobalFree(h);
        out->mem = nullptr;
    }
    Release(props);
    Release(frame);
    Release(enc);
    Release(stream);   // fDeleteOnRelease is FALSE: the HGLOBAL survives
    Release(conv);
    Release(f);
    return hr;
}

HRESULT EncodeImage(const Image* img, int format, int jpegQuality, EncodedImage* out)
{
    return Encode(img, format, jpegQuality, false, out);
}

HRESULT EncodeThumb(const Image* img, int w, int h, EncodedImage* out)
{
    const double scale = fmin(fmin((double)w / img->w, (double)h / img->h), 2.0);
    const int tw = (int)fmax(img->w * scale, 1.0), th = (int)fmax(img->h * scale, 1.0);
    IWICImagingFactory* f = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    ImageSource src(img, GUID_WICPixelFormat32bppBGR);
    Image thumb = {};
    HRESULT hr = ImageAlloc(&thumb, w, h) ? S_OK : E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f));
    if (SUCCEEDED(hr)) hr = f->CreateBitmapScaler(&scaler);
    if (SUCCEEDED(hr)) hr = scaler->Initialize(&src, (UINT)tw, (UINT)th, WICBitmapInterpolationModeFant);
    if (SUCCEEDED(hr)) {
        const int left = (w - tw) / 2, top = (h - th) / 2;
        DWORD* at = thumb.px + (SIZE_T)top * w + left;
        hr = scaler->CopyPixels(nullptr, (UINT)w * 4, (UINT)((SIZE_T)w * (h - top) - left) * 4, (BYTE*)at);
        for (int y = 0; y < th; y++)
            for (int x = 0; x < tw; x++) at[(SIZE_T)y * w + x] |= 0xFF000000;
    }
    if (SUCCEEDED(hr)) hr = Encode(&thumb, FORMAT_PNG, 0, true, out);
    ImageFree(&thumb);
    Release(scaler);
    Release(f);
    return hr;
}

void EncodedFree(EncodedImage* e)
{
    if (e->mem) GlobalFree(e->mem);
    e->mem = nullptr;
    e->size = 0;
}

// ---- clipboard ----

static HGLOBAL CopyGlobal(const EncodedImage* e)
{
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, e->size);
    if (!h) return nullptr;
    void* dst = GlobalLock(h);
    const void* src = GlobalLock(e->mem);
    if (dst && src) CopyMemory(dst, src, e->size);
    if (src) GlobalUnlock(e->mem);
    if (dst) GlobalUnlock(h);
    if (!dst || !src) { GlobalFree(h); return nullptr; }
    return h;
}

// CF_DIBV5: 32 bpp BI_RGB, bottom-up, alpha 255. Windows derives CF_DIB and CF_BITMAP
// from it for programs that ask for those.
static HGLOBAL MakeDibV5(const Image* img)
{
    SIZE_T pixels = (SIZE_T)img->w * img->h * 4;
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPV5HEADER) + pixels);
    if (!h) return nullptr;
    BYTE* p = (BYTE*)GlobalLock(h);
    if (!p) { GlobalFree(h); return nullptr; }
    BITMAPV5HEADER* bh = (BITMAPV5HEADER*)p;
    ZeroMemory(bh, sizeof(*bh));
    bh->bV5Size = sizeof(*bh);
    bh->bV5Width = img->w;
    bh->bV5Height = img->h;   // positive: bottom-up, the layout every reader handles
    bh->bV5Planes = 1;
    bh->bV5BitCount = 32;
    bh->bV5Compression = BI_RGB;
    bh->bV5SizeImage = (DWORD)pixels;
    bh->bV5CSType = LCS_sRGB;
    bh->bV5Intent = LCS_GM_IMAGES;
    DWORD* dst = (DWORD*)(p + sizeof(*bh));
    const __m128i opaque = _mm_set1_epi32((int)0xFF000000u);
    for (int y = 0; y < img->h; y++) {
        const DWORD* src = img->px + (size_t)(img->h - 1 - y) * img->w;
        DWORD* row = dst + (size_t)y * img->w;
        int x = 0;
        for (; x + 4 <= img->w; x += 4)
            _mm_storeu_si128((__m128i*)(row + x), _mm_or_si128(_mm_loadu_si128((const __m128i*)(src + x)), opaque));
        for (; x < img->w; x++) row[x] = src[x] | 0xFF000000u;
    }
    GlobalUnlock(h);
    return h;
}

// Another program can hold the clipboard open for a moment. Tries for about half a second.
bool ClipboardOpen(HWND owner)
{
    for (int i = 0; i < 25; i++) {
        if (OpenClipboard(owner)) return true;
        Sleep(20);
    }
    return false;
}

ClipResult ClipboardPutImage(HWND owner, const Image* img, int formats)
{
    HGLOBAL dib = formats & CLIP_DIB ? MakeDibV5(img) : nullptr;
    if ((formats & CLIP_DIB) && !dib) return CLIP_FAILED;
    if (!ClipboardOpen(owner)) {
        if (dib) GlobalFree(dib);
        return CLIP_BUSY;
    }
    bool ok = EmptyClipboard() != FALSE;
    if (ok && (formats & CLIP_PNG)) {
        SetLastError(ERROR_SUCCESS);
        SetClipboardData(RegisterClipboardFormatW(L"PNG"), nullptr);   // returns null for a promise, so the error tells
        ok = GetLastError() == ERROR_SUCCESS;
    }
    if (ok && dib) {
        ok = SetClipboardData(CF_DIBV5, dib) != nullptr;
        if (ok) dib = nullptr;   // the clipboard owns it now
    }
    CloseClipboard();
    if (dib) GlobalFree(dib);
    return ok ? CLIP_OK : CLIP_FAILED;
}

bool ClipboardGivePng(const EncodedImage* png)
{
    HGLOBAL h = png->mem ? CopyGlobal(png) : nullptr;
    if (h && SetClipboardData(RegisterClipboardFormatW(L"PNG"), h)) return true;
    if (h) GlobalFree(h);
    return false;
}

bool ClipboardMovePng(EncodedImage* png)
{
    if (!png->mem) return false;
    if (SetClipboardData(RegisterClipboardFormatW(L"PNG"), png->mem)) {
        png->mem = nullptr;
        png->size = 0;
        return true;
    }
    return false;
}

// ---- files ----

static DWORD WriteAll(HANDLE f, const void* bytes, SIZE_T size)
{
    DWORD written = 0;
    if (WriteFile(f, bytes, (DWORD)size, &written, nullptr)) return written == size ? ERROR_SUCCESS : ERROR_DISK_FULL;
    return GetLastError();
}

DWORD SaveReplace(const wchar_t* path, const void* bytes, SIZE_T size)
{
    wchar_t dir[MAX_PATH], temp[MAX_PATH];
    lstrcpynW(dir, path, MAX_PATH);
    wchar_t* slash = nullptr;
    for (wchar_t* p = dir; *p; p++)
        if (*p == L'\\' || *p == L'/') slash = p;
    if (!slash) return ERROR_BAD_PATHNAME;
    slash[1] = 0;
    if (!GetTempFileNameW(dir, L"snp", 0, temp)) return GetLastError();
    HANDLE f = CreateFileW(temp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD err = f == INVALID_HANDLE_VALUE ? GetLastError() : WriteAll(f, bytes, size);
    if (f != INVALID_HANDLE_VALUE && !CloseHandle(f) && !err) err = GetLastError();
    if (!err && !MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING)) err = GetLastError();
    if (err) DeleteFileW(temp);
    return err;
}

DWORD SaveUnique(const wchar_t* dir, const wchar_t* pattern, const NameTokens* tokens,
                 const wchar_t* ext, const void* bytes, SIZE_T size, wchar_t* outPath, int cch)
{
    const bool counter = PatternHasCounter(pattern);
    wchar_t name[MAX_PATH];
    auto build = [&](int k) {
        // With {n} the counter lives in the name; without it, _k is appended.
        wchar_t sfx[16] = L"";
        if (!counter && k > 1) wsprintfW(sfx, L"_%d", k);
        if (!ExpandPattern(pattern, tokens, counter ? k : 1, name, MAX_PATH)) return false;
        if (lstrlenW(dir) + 1 + lstrlenW(name) + lstrlenW(sfx) + 1 + lstrlenW(ext) >= cch) return false;
        wsprintfW(outPath, L"%s\\%s%s.%s", dir, name, sfx, ext);
        return true;
    };
    auto taken = [&](int k) { return build(k) && GetFileAttributesW(outPath) != INVALID_FILE_ATTRIBUTES; };
    // Doubling finds a free number and halving a free one right after a taken one: 30 looks for 10,000 files.
    int free = 1;
    while (free < 1 << 29 && taken(free)) free *= 2;
    for (int below = free / 2; free - below > 1;) {
        const int k = below + (free - below) / 2;
        if (taken(k)) below = k;
        else free = k;
    }
    for (int k = free; k < free + 100; k++) {
        if (!build(k)) return ERROR_FILENAME_EXCED_RANGE;
        HANDLE f = CreateFileW(outPath, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) {
            const DWORD err = GetLastError();
            if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) continue;   // another program was faster
            return err;
        }
        DWORD err = WriteAll(f, bytes, size);
        if (!CloseHandle(f) && !err) err = GetLastError();
        if (err) DeleteFileW(outPath);
        return err;
    }
    return ERROR_FILE_EXISTS;
}