// Ultra-minimal hotkey manager for LiteShot:
//   1. Kernel RegisterHotKey (zero hooks, zero extra threads) for any free shortcut.
//   2. Minimal WH_KEYBOARD_LL fallback on a dedicated THREAD_PRIORITY_HIGHEST thread ONLY when
//      RegisterHotKey fails (e.g. Win+Shift+S owned by Explorer) and takeover is enabled.
//      Normal typing and WASD gaming (including S and Shift+S) execute zero syscalls.
#pragma once
#include <windows.h>
#include "common/hotkey_spec.h"

#define WM_LITESHOT_TRIGGER (WM_APP + 10)
#define LITESHOT_HOTKEY_ID 1

enum HotkeyArmResult {
    HK_ARM_OK,
    HK_ARM_TAKEN,
    HK_ARM_HOOK_FAILED,
};

HotkeyArmResult HotkeyArm(HWND hwnd, const HotkeySpec* spec, bool takeover, DWORD* win32Error);
void HotkeyDisarm(HWND hwnd);
bool HotkeyIsArmed();
bool HotkeyUsesHook();
const wchar_t* HotkeyMethodLabel();
