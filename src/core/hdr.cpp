#include "core/hdr.h"
#include <d3d11.h>
#include <dxgi1_6.h>
#include <emmintrin.h>
#include <math.h>
#include <string.h>

template <class T> static void Release(T*& p)
{
    if (p) { p->Release(); p = nullptr; }
}

static float g_halfLut[32768];
static bool g_halfLutReady;

static void EnsureHalfLut()
{
    if (g_halfLutReady) return;
    for (int i = 0; i < 32768; i++) {
        UINT32 u = (UINT32)i << 13;
        float f;
        memcpy(&f, &u, 4);
        g_halfLut[i] = f * 0x1p112f;
    }
    g_halfLutReady = true;
}

static inline float Half(WORD h)   // negative values are outside sRGB: 0
{
    return (h & 0x8000) ? 0.0f : g_halfLut[h];
}

static inline float FastSqrt(float v)
{
    return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(v)));
}

static const BYTE* SrgbLut()
{
    static BYTE srgb[4096];   // indexed by the square root of the linear value, which spreads the dark end
    if (!srgb[4095])
        for (int i = 0; i < 4096; i++) {
            const float q = i / 4095.0f, v = q * q;
            srgb[i] = (BYTE)((v <= 0.0031308f ? 12.92f * v : 1.055f * powf(v, 1 / 2.4f) - 0.055f) * 255.0f + 0.5f);
        }
    return srgb;
}

static void HdrRowsToSdr(const BYTE* src, UINT pitch, int w, int h, float white, DWORD* out)
{
    EnsureHalfLut();
    const BYTE* srgb = SrgbLut();
    const float scale = 1.0f / white, limit = 125.0f;   // 10,000 nits, the most HDR10 can say
    const SIZE_T n = (SIZE_T)w * h;
    SIZE_T brighter = 0;
    float peak = 1.0f;
    for (int y = 0; y < h; y++) {
        const WORD* row = (const WORD*)(src + (SIZE_T)y * pitch);
        for (int x = 0; x < w; x++) {
            const float r = Half(row[4 * x]), g = Half(row[4 * x + 1]), b = Half(row[4 * x + 2]);
            const float m = fminf(fmaxf(r, fmaxf(g, b)), limit) * scale;
            brighter += m > 1.05f;
            if (m > peak) peak = m;
        }
    }
    // Compressed: a curve from the knee to the peak that starts with slope 1, so there is no visible step.
    const bool compress = brighter * 50 > n;
    const float knee = compress ? 0.75f : 1.0f;
    const float s = compress ? 1.0f / ((peak - knee) / (1.0f - knee) - 1.0f) : 0.0f;
    const float invSpan = compress ? 1.0f / (peak - knee) : 0.0f;

    for (int y = 0; y < h; y++) {
        const WORD* row = (const WORD*)(src + (SIZE_T)y * pitch);
        DWORD* dst = out + (SIZE_T)y * w;
        for (int x = 0; x < w; x++) {
            float r = fminf(Half(row[4 * x]), limit) * scale;
            float g = fminf(Half(row[4 * x + 1]), limit) * scale;
            float b = fminf(Half(row[4 * x + 2]), limit) * scale;
            const float m = fmaxf(r, fmaxf(g, b));
            if (m > knee) {
                const float t = compress ? (m - knee) * invSpan : 0.0f;
                const float k = (knee + (1.0f - knee) * t * (1.0f + s) / (t + s + 1e-9f)) / m;
                r *= k; g *= k; b *= k;
            }
            const DWORD pr = srgb[(int)(FastSqrt(r < 1.0f ? r : 1.0f) * 4095.0f + 0.5f)];
            const DWORD pg = srgb[(int)(FastSqrt(g < 1.0f ? g : 1.0f) * 4095.0f + 0.5f)];
            const DWORD pb = srgb[(int)(FastSqrt(b < 1.0f ? b : 1.0f) * 4095.0f + 0.5f)];
            dst[x] = (pr << 16) | (pg << 8) | pb;
        }
    }
}

void HdrToSdr(const WORD* rgba, SIZE_T n, float white, DWORD* out)
{
    HdrRowsToSdr((const BYTE*)rgba, (UINT)(n * 8), (int)n, 1, white, out);
}

// The output that shows mon, and a device on its adapter.
static bool OpenOutput(HMONITOR mon, ID3D11Device** dev, ID3D11DeviceContext** ctx, IDXGIOutput5** out)
{
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT a = 0; !*out && factory->EnumAdapters1(a, &adapter) == S_OK; a++) {
        IDXGIOutput* o = nullptr;
        for (UINT i = 0; !*out && adapter->EnumOutputs(i, &o) == S_OK; i++) {
            DXGI_OUTPUT_DESC d;
            if (SUCCEEDED(o->GetDesc(&d)) && d.Monitor == mon &&
                SUCCEEDED(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                            nullptr, 0, D3D11_SDK_VERSION, dev, nullptr, ctx)))
                o->QueryInterface(IID_PPV_ARGS(out));
            Release(o);
        }
        Release(adapter);
    }
    Release(factory);
    return *out != nullptr;
}

// Copies the unrotated picture src (sw * sh, pitch in bytes) into out the way the monitor shows it.
// Zero-copy fast path for unrotated monitors (saves 66 MB at 4K).
static bool ToSdr(const BYTE* src, UINT pitch, int sw, int sh, DXGI_MODE_ROTATION rot, float white, DWORD* out, int w)
{
    if (rot == DXGI_MODE_ROTATION_IDENTITY || rot == DXGI_MODE_ROTATION_UNSPECIFIED) {
        HdrRowsToSdr(src, pitch, sw, sh, white, out);
        return true;
    }
    const SIZE_T n = (SIZE_T)sw * sh;
    WORD* flat = (WORD*)VirtualAlloc(nullptr, n * 8, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!flat) return false;
    for (int y = 0; y < sh; y++)
        for (int x = 0; x < sw; x++) {
            const int dx = rot == DXGI_MODE_ROTATION_ROTATE90 ? sh - 1 - y : rot == DXGI_MODE_ROTATION_ROTATE180 ? sw - 1 - x : y;
            const int dy = rot == DXGI_MODE_ROTATION_ROTATE90 ? x : rot == DXGI_MODE_ROTATION_ROTATE180 ? sh - 1 - y : sw - 1 - x;
            memcpy(flat + ((SIZE_T)dy * w + dx) * 4, src + (SIZE_T)y * pitch + (SIZE_T)x * 8, 8);
        }
    HdrToSdr(flat, n, white, out);
    VirtualFree(flat, 0, MEM_RELEASE);
    return true;
}

bool HdrGrab(HMONITOR mon, float white, DWORD* out, int w, int h)
{
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGIOutput5* output = nullptr;
    IDXGIOutputDuplication* dup = nullptr;
    IDXGIResource* res = nullptr;
    ID3D11Texture2D *tex = nullptr, *copy = nullptr;
    bool ok = false;
    const DXGI_FORMAT want = DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (OpenOutput(mon, &dev, &ctx, &output) && SUCCEEDED(output->DuplicateOutput1(dev, 0, 1, &want, &dup))) {
        // The first frame can come before the desktop was copied into it: it has no present time then.
        DXGI_OUTDUPL_FRAME_INFO info = {};
        for (int i = 0; i < 10 && !info.LastPresentTime.QuadPart; i++) {
            if (res) dup->ReleaseFrame();
            Release(res);
            if (FAILED(dup->AcquireNextFrame(50, &info, &res))) info = {};
        }
        if (res && SUCCEEDED(res->QueryInterface(IID_PPV_ARGS(&tex)))) {
            D3D11_TEXTURE2D_DESC d;
            tex->GetDesc(&d);
            DXGI_OUTDUPL_DESC dd;
            dup->GetDesc(&dd);
            const bool side = dd.Rotation == DXGI_MODE_ROTATION_ROTATE90 || dd.Rotation == DXGI_MODE_ROTATION_ROTATE270;
            D3D11_MAPPED_SUBRESOURCE map;
            d.Usage = D3D11_USAGE_STAGING;
            d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            d.BindFlags = d.MiscFlags = 0;
            if (d.Format == want && (int)(side ? d.Height : d.Width) == w && (int)(side ? d.Width : d.Height) == h &&
                SUCCEEDED(dev->CreateTexture2D(&d, nullptr, &copy))) {
                ctx->CopyResource(copy, tex);
                if (SUCCEEDED(ctx->Map(copy, 0, D3D11_MAP_READ, 0, &map))) {
                    ok = ToSdr((const BYTE*)map.pData, map.RowPitch, (int)d.Width, (int)d.Height, dd.Rotation, white, out, w);
                    ctx->Unmap(copy, 0);
                }
            }
        }
    }
    Release(copy);
    Release(tex);
    if (res) dup->ReleaseFrame();
    Release(res);
    Release(dup);
    Release(output);
    Release(ctx);
    Release(dev);
    return ok;
}
