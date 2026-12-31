// Typed values on top of ini.h: booleans, integers, #RRGGBB colors and named choices.
// A value that does not parse counts as missing, so the caller keeps its default.
#pragma once
#include "ini.h"
#include <initializer_list>
#include <stdlib.h>
#include <wchar.h>

inline bool IniEqI(const wchar_t* a, const wchar_t* b)
{
    return CompareStringOrdinal(a, -1, b, -1, TRUE) == CSTR_EQUAL;
}

inline bool IniGetBool(const IniDoc* d, const wchar_t* sec, const wchar_t* key, bool* out)
{
    wchar_t v[16];
    if (!IniGet(d, sec, key, v, 16)) return false;
    for (const wchar_t* yes : { L"true", L"1", L"yes", L"on" })
        if (IniEqI(v, yes)) { *out = true; return true; }
    for (const wchar_t* no : { L"false", L"0", L"no", L"off" })
        if (IniEqI(v, no)) { *out = false; return true; }
    return false;
}

// Out-of-range values are clamped.
inline bool IniGetInt(const IniDoc* d, const wchar_t* sec, const wchar_t* key, int lo, int hi, int* out)
{
    wchar_t v[24], *end;
    if (!IniGet(d, sec, key, v, 24) || !v[0]) return false;
    long n = wcstol(v, &end, 10);
    if (*end) return false;
    *out = n < lo ? lo : n > hi ? hi : (int)n;
    return true;
}

// #RRGGBB, returned as 0xRRGGBB. Strictly checks all 6 hex digits.
inline bool IniGetColor(const IniDoc* d, const wchar_t* sec, const wchar_t* key, unsigned* out)
{
    wchar_t v[16];
    if (!IniGet(d, sec, key, v, 16) || v[0] != L'#' || wcslen(v) != 7) return false;
    unsigned n = 0;
    for (int i = 1; i < 7; i++) {
        const wchar_t c = v[i];
        const unsigned h = c >= L'0' && c <= L'9' ? (unsigned)(c - L'0')
                         : c >= L'a' && c <= L'f' ? (unsigned)(c - L'a' + 10)
                         : c >= L'A' && c <= L'F' ? (unsigned)(c - L'A' + 10) : 16u;
        if (h >= 16u) return false;
        n = (n << 4) | h;
    }
    *out = n;
    return true;
}

// names[i] is the text for value i.
inline bool IniGetChoice(const IniDoc* d, const wchar_t* sec, const wchar_t* key, const wchar_t* const* names, int count, int* out)
{
    wchar_t v[64];
    if (!IniGet(d, sec, key, v, 64)) return false;
    for (int i = 0; i < count; i++)
        if (IniEqI(v, names[i])) { *out = i; return true; }
    return false;
}

inline bool IniSetBool(IniDoc* d, const wchar_t* sec, const wchar_t* key, bool v) { return IniSet(d, sec, key, v ? L"true" : L"false"); }

inline bool IniSetInt(IniDoc* d, const wchar_t* sec, const wchar_t* key, int v)
{
    wchar_t s[16];
    swprintf(s, 16, L"%d", v);
    return IniSet(d, sec, key, s);
}

inline bool IniSetColor(IniDoc* d, const wchar_t* sec, const wchar_t* key, unsigned rgb)
{
    wchar_t s[16];
    swprintf(s, 16, L"#%06X", rgb & 0xFFFFFF);
    return IniSet(d, sec, key, s);
}
