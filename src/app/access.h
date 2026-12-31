// What screen readers get from an overlay window: the items of the bars on it. Windows' UI Automation reads MSAA
// objects through its bridge. oleacc.dll loads only when a screen reader asks.
#pragma once
#include <windows.h>

struct AccessItem {
    RECT r;                      // virtual-screen pixels
    long role, state;            // ROLE_SYSTEM_*, STATE_SYSTEM_*
    wchar_t name[80], value[40], keys[24];
};

// The window's items count from 1. Returns false when there is no such item.
bool AccessGet(HWND hwnd, long child, AccessItem* out);
long AccessCount(HWND hwnd);
long AccessFocus(HWND hwnd);     // the item with the keyboard focus, 0 for none
void AccessPress(HWND hwnd, long child);

LRESULT AccessObject(HWND hwnd, WPARAM wp, LPARAM lp);   // the answer to WM_GETOBJECT, 0 to leave it to Windows
