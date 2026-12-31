#include "core/finish.h"
#include <objbase.h>
#include "common/paths.h"

struct Job {
    Image img;
    const Settings* s;
    NameTokens tokens;
    bool save;
    bool promised;        // the clipboard waits for the PNG
    HWND wnd;             // owns the clipboard
    HANDLE pngDone;
    EncodedImage png;
    FinishResult r;
    FinishDone done;
};

static int g_jobs;
static const UINT kWorkDone = WM_APP;

// The [saving] folder, with yyyy-MM when subfolder_by_date is set. Creates it.
static HRESULT SaveFolder(const Job& j, wchar_t dir[MAX_PATH])
{
    if (!PathExpandFolder(j.s->folder, dir, MAX_PATH)) {
        lstrcpynW(dir, j.s->folder, MAX_PATH);
        return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    }
    if (j.s->subfolderByDate) {
        wchar_t sub[8];
        DateSubfolder(&j.tokens.time, sub);
        if (lstrlenW(dir) + 1 + lstrlenW(sub) >= MAX_PATH) return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
        lstrcatW(dir, L"\\");
        lstrcatW(dir, sub);
    }
    return PathEnsureDir(dir) ? S_OK : HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}

static HRESULT Save(Job* j)
{
    const int format = j->s->format;
    wchar_t dir[MAX_PATH];
    HRESULT hr = SaveFolder(*j, dir);
    EncodedImage own = {};
    const bool reuse = format == FORMAT_PNG && j->png.mem;
    if (SUCCEEDED(hr) && !reuse) hr = EncodeImage(&j->img, format, j->s->jpegQuality, &own);
    if (SUCCEEDED(hr)) {
        const EncodedImage& file = reuse ? j->png : own;
        const wchar_t* ext = format == FORMAT_JPG ? L"jpg" : format == FORMAT_BMP ? L"bmp" : L"png";
        const void* p = GlobalLock(file.mem);
        hr = p ? HRESULT_FROM_WIN32(SaveUnique(dir, j->s->filenamePattern, &j->tokens, ext, p, file.size, j->r.path, MAX_PATH))
               : E_OUTOFMEMORY;
        if (p) GlobalUnlock(file.mem);
    }
    EncodedFree(&own);
    if (FAILED(hr)) lstrcpyW(j->r.path, dir);
    return hr;
}

static DWORD WINAPI Work(void* p)
{
    Job* j = (Job*)p;
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (j->promised) EncodeImage(&j->img, FORMAT_PNG, 0, &j->png);
    SetEvent(j->pngDone);
    if (j->save) {
        j->r.error = Save(j);
        j->r.saved = SUCCEEDED(j->r.error);
    }
    ImageFree(&j->img);
    if (SUCCEEDED(co)) CoUninitialize();
    PostMessageW(j->wnd, kWorkDone, 0, 0);
    return 0;
}

static LRESULT CALLBACK JobProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Job* j = (Job*)GetWindowLongPtrW(wnd, GWLP_USERDATA);
    if (!j) return DefWindowProcW(wnd, msg, wp, lp);
    switch (msg) {
    case WM_RENDERFORMAT:   // somebody pastes before the PNG is there. The clipboard is open already
        WaitForSingleObject(j->pngDone, INFINITE);
        if (ClipboardGivePng(&j->png)) j->promised = false;
        return 0;
    case WM_DESTROYCLIPBOARD:   // something else was copied since
        j->promised = false;
        return 0;
    case kWorkDone:
        if (j->promised) {
            const bool given = ClipboardOpen(wnd) && GetClipboardOwner() == wnd && ClipboardMovePng(&j->png);
            CloseClipboard();
            // Without it there is still the bitmap, unless PNG is all that was asked for.
            if (!given && j->promised && !(j->s->clipboardFormats & CLIP_DIB)) j->r.clip = CLIP_FAILED;
        }
        SetWindowLongPtrW(wnd, GWLP_USERDATA, 0);
        DestroyWindow(wnd);
        j->done(j->r);
        CloseHandle(j->pngDone);
        EncodedFree(&j->png);
        HeapFree(GetProcessHeap(), 0, j);
        g_jobs--;
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

void FinishStart(Image* img, const Settings* s, bool save, const wchar_t* saved, const NameTokens& tokens, FinishDone done)
{
    WNDCLASSW wc = {};
    wc.lpfnWndProc = JobProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LiteShot.Finish";
    RegisterClassW(&wc);   // fails harmlessly the second time
    Job* j = (Job*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Job));
    HWND wnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    HANDLE pngDone = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!j || !wnd || !pngDone) {
        FinishResult r = {};
        r.clip = CLIP_FAILED;
        r.error = E_OUTOFMEMORY;
        ImageFree(img);
        if (j) HeapFree(GetProcessHeap(), 0, j);
        if (wnd) DestroyWindow(wnd);
        if (pngDone) CloseHandle(pngDone);
        done(r);
        return;
    }
    j->img = *img;
    ZeroMemory(img, sizeof(*img));
    j->s = s;
    j->tokens = tokens;
    j->wnd = wnd;
    j->pngDone = pngDone;
    j->done = done;
    if (saved) {
        lstrcpynW(j->r.path, saved, MAX_PATH);
        j->r.saved = true;
    }
    SetWindowLongPtrW(wnd, GWLP_USERDATA, (LONG_PTR)j);
    j->r.clip = ClipboardPutImage(wnd, &j->img, s->clipboardFormats);
    j->promised = j->r.clip == CLIP_OK && (s->clipboardFormats & CLIP_PNG);
    j->r.rescued = j->r.clip != CLIP_OK && !save && !saved;
    j->save = save || j->r.rescued;
    g_jobs++;
    HANDLE thread = CreateThread(nullptr, 0, Work, j, 0, nullptr);
    if (thread) CloseHandle(thread);
    else Work(j);
}

void FinishWait()
{
    MSG m;
    while (g_jobs && GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}
