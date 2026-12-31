#include "app/access.h"
#include <oleauto.h>
#include <oleacc.h>

typedef LRESULT(WINAPI* LresultFn)(REFIID, WPARAM, LPUNKNOWN);
typedef HRESULT(WINAPI* FromWindowFn)(HWND, DWORD, REFIID, void**);
static LresultFn g_lresult;
static FromWindowFn g_fromWindow;

static bool Self(const VARIANT& v) { return v.vt == VT_I4 && v.lVal == CHILDID_SELF; }

static HRESULT Text(const wchar_t* s, BSTR* out)
{
    *out = s[0] ? SysAllocString(s) : nullptr;
    return *out ? S_OK : S_FALSE;
}

struct Access : IAccessible {
    LONG refs = 1;
    HWND hwnd;
    explicit Access(HWND h) : hwnd(h) {}

    bool Get(const VARIANT& v, AccessItem* it) const { return v.vt == VT_I4 && v.lVal > 0 && AccessGet(hwnd, v.lVal, it); }

    HRESULT __stdcall QueryInterface(REFIID id, void** out) override
    {
        const bool mine = id == __uuidof(IUnknown) || id == __uuidof(IDispatch) || id == __uuidof(IAccessible);
        *out = mine ? this : nullptr;
        if (!mine) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG __stdcall AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
    ULONG __stdcall Release() override
    {
        const LONG n = InterlockedDecrement(&refs);
        if (!n) delete this;
        return (ULONG)n;
    }
    HRESULT __stdcall GetTypeInfoCount(UINT* n) override { *n = 0; return S_OK; }
    HRESULT __stdcall GetTypeInfo(UINT, LCID, ITypeInfo**) override { return E_NOTIMPL; }
    HRESULT __stdcall GetIDsOfNames(REFIID, LPOLESTR*, UINT, LCID, DISPID*) override { return E_NOTIMPL; }
    HRESULT __stdcall Invoke(DISPID, REFIID, LCID, WORD, DISPPARAMS*, VARIANT*, EXCEPINFO*, UINT*) override { return E_NOTIMPL; }

    HRESULT __stdcall get_accParent(IDispatch** out) override
    {
        return g_fromWindow(hwnd, (DWORD)OBJID_WINDOW, __uuidof(IDispatch), (void**)out);
    }
    HRESULT __stdcall get_accChildCount(long* n) override { *n = AccessCount(hwnd); return S_OK; }
    HRESULT __stdcall get_accChild(VARIANT, IDispatch** out) override { *out = nullptr; return S_FALSE; }   // simple elements
    HRESULT __stdcall get_accName(VARIANT v, BSTR* out) override
    {
        AccessItem it;
        return Self(v) ? Text(L"Screenshot", out) : Get(v, &it) ? Text(it.name, out) : E_INVALIDARG;
    }
    HRESULT __stdcall get_accValue(VARIANT v, BSTR* out) override
    {
        AccessItem it;
        *out = nullptr;
        return Get(v, &it) ? Text(it.value, out) : S_FALSE;
    }
    HRESULT __stdcall get_accDescription(VARIANT, BSTR* out) override { *out = nullptr; return S_FALSE; }
    HRESULT __stdcall get_accRole(VARIANT v, VARIANT* out) override
    {
        AccessItem it;
        out->vt = VT_I4;
        out->lVal = Self(v) ? ROLE_SYSTEM_PANE : Get(v, &it) ? it.role : ROLE_SYSTEM_CLIENT;
        return S_OK;
    }
    HRESULT __stdcall get_accState(VARIANT v, VARIANT* out) override
    {
        AccessItem it;
        out->vt = VT_I4;
        out->lVal = 0;
        if (Self(v)) return S_OK;
        if (!Get(v, &it)) return E_INVALIDARG;
        out->lVal = (LONG)(it.state | (AccessFocus(hwnd) == v.lVal ? STATE_SYSTEM_FOCUSED : 0));
        return S_OK;
    }
    HRESULT __stdcall get_accHelp(VARIANT, BSTR* out) override { *out = nullptr; return S_FALSE; }
    HRESULT __stdcall get_accHelpTopic(BSTR* out, VARIANT, long*) override { *out = nullptr; return S_FALSE; }
    HRESULT __stdcall get_accKeyboardShortcut(VARIANT v, BSTR* out) override
    {
        AccessItem it;
        *out = nullptr;
        return Get(v, &it) ? Text(it.keys, out) : S_FALSE;
    }
    HRESULT __stdcall get_accFocus(VARIANT* out) override
    {
        out->vt = VT_I4;
        out->lVal = AccessFocus(hwnd);
        return S_OK;
    }
    HRESULT __stdcall get_accSelection(VARIANT* out) override { out->vt = VT_EMPTY; return S_FALSE; }
    HRESULT __stdcall get_accDefaultAction(VARIANT v, BSTR* out) override { return Text(Self(v) ? L"" : L"Press", out); }
    HRESULT __stdcall accSelect(long, VARIANT) override { return E_NOTIMPL; }
    HRESULT __stdcall accLocation(long* x, long* y, long* w, long* h, VARIANT v) override
    {
        AccessItem it = {};
        if (Self(v)) GetWindowRect(hwnd, &it.r);
        else if (!Get(v, &it)) return E_INVALIDARG;
        *x = it.r.left;
        *y = it.r.top;
        *w = it.r.right - it.r.left;
        *h = it.r.bottom - it.r.top;
        return S_OK;
    }
    HRESULT __stdcall accNavigate(long dir, VARIANT from, VARIANT* out) override
    {
        out->vt = VT_EMPTY;
        const long n = AccessCount(hwnd);
        long c;
        if (dir == NAVDIR_FIRSTCHILD && Self(from)) c = 1;
        else if (dir == NAVDIR_LASTCHILD && Self(from)) c = n;
        else if (Self(from)) return E_NOTIMPL;
        else if (dir == NAVDIR_NEXT || dir == NAVDIR_DOWN || dir == NAVDIR_RIGHT) c = from.lVal + 1;
        else if (dir == NAVDIR_PREVIOUS || dir == NAVDIR_UP || dir == NAVDIR_LEFT) c = from.lVal - 1;
        else return E_NOTIMPL;
        if (c < 1 || c > n) return S_FALSE;
        out->vt = VT_I4;
        out->lVal = c;
        return S_OK;
    }
    HRESULT __stdcall accHitTest(long x, long y, VARIANT* out) override
    {
        out->vt = VT_I4;
        out->lVal = CHILDID_SELF;
        AccessItem it;
        for (long c = AccessCount(hwnd); c > 0; c--)   // backwards: an open menu comes after its bar
            if (AccessGet(hwnd, c, &it) && PtInRect(&it.r, POINT{ x, y })) {
                out->lVal = c;
                break;
            }
        return S_OK;
    }
    HRESULT __stdcall accDoDefaultAction(VARIANT v) override
    {
        AccessItem it;
        if (!Get(v, &it) || (it.state & STATE_SYSTEM_UNAVAILABLE)) return E_INVALIDARG;
        AccessPress(hwnd, v.lVal);
        return S_OK;
    }
    HRESULT __stdcall put_accName(VARIANT, BSTR) override { return E_NOTIMPL; }
    HRESULT __stdcall put_accValue(VARIANT, BSTR) override { return E_NOTIMPL; }
};

LRESULT AccessObject(HWND hwnd, WPARAM wp, LPARAM lp)
{
    if ((LONG)lp != OBJID_CLIENT) return 0;
    if (!g_lresult) {
        HMODULE dll = LoadLibraryExW(L"oleacc.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        g_fromWindow = dll ? (FromWindowFn)(void*)GetProcAddress(dll, "AccessibleObjectFromWindow") : nullptr;
        if (g_fromWindow) g_lresult = (LresultFn)(void*)GetProcAddress(dll, "LresultFromObject");
        if (!g_lresult) return 0;
    }
    Access* a = new Access(hwnd);
    const LRESULT r = g_lresult(__uuidof(IAccessible), wp, a);
    a->Release();
    return r;
}
