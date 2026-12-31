#include "app/hotkey.h"

// Tag for dummy key events injected by LiteShot so the hook ignores them immediately.
static const ULONG_PTR kInjectTag = 0x4C534854;   // "LSHT"
// Unassigned VK injected before Win/Alt key-up after swallowing a combo, preventing Start menu / menu bar activation.
static const WORD kDummyVk = 0xE8;

static HHOOK g_hook;
static volatile LONG g_hookActive;
static HANDLE g_thread;
static DWORD g_threadId;
static DWORD g_hookError;
static HWND g_target;
static bool g_registered;
static UINT g_mods, g_vk;

static bool g_swallowing;
static bool g_comboUsed;
// Cached modifier state (bits 0..7 = LWin, RWin, LShift, RShift, LCtrl, RCtrl, LAlt, RAlt).
// Kept in L1 cache so normal typing & WASD/Shift+S gaming make ZERO syscalls.
static BYTE g_modKeys;

static inline bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

static inline UINT HintMods()
{
    UINT m = 0;
    if (g_modKeys & 0x03) m |= MOD_WIN;
    if (g_modKeys & 0x0C) m |= MOD_SHIFT;
    if (g_modKeys & 0x30) m |= MOD_CONTROL;
    if (g_modKeys & 0xC0) m |= MOD_ALT;
    return m;
}

// Called ONLY when vk == g_vk AND cached modifiers match g_mods (e.g. Win+Shift+S).
// Resyncs g_modKeys from the kernel so missed key-ups across lock screen / UAC self-heal.
static UINT SyncModKeys()
{
    BYTE k = 0;
    if (KeyDown(VK_LWIN)) k |= 0x01;
    if (KeyDown(VK_RWIN)) k |= 0x02;
    if (KeyDown(VK_LSHIFT)) k |= 0x04;
    if (KeyDown(VK_RSHIFT)) k |= 0x08;
    if (KeyDown(VK_LCONTROL)) k |= 0x10;
    if (KeyDown(VK_RCONTROL)) k |= 0x20;
    if (KeyDown(VK_LMENU)) k |= 0x40;
    if (KeyDown(VK_RMENU)) k |= 0x80;
    g_modKeys = k;
    return HintMods();
}

static void SendDummyKey()
{
    INPUT in[2] = {};
    in[0].type = INPUT_KEYBOARD;
    in[0].ki.wVk = kDummyVk;
    in[0].ki.dwExtraInfo = kInjectTag;
    in[1].type = INPUT_KEYBOARD;
    in[1].ki.wVk = kDummyVk;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    in[1].ki.dwExtraInfo = kInjectTag;
    SendInput(2, in, sizeof(INPUT));
}

// Minimal hot-path callback: no locks, no allocations, no I/O, and ZERO syscalls for every normal key
// (including WASD and Shift+S in games, because Win is not held).
static LRESULT CALLBACK HookProc(int code, WPARAM wp, LPARAM lp)
{
    if (code != HC_ACTION) return CallNextHookEx(g_hook, code, wp, lp);
    const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)lp;
    if (k->dwExtraInfo == kInjectTag) return CallNextHookEx(g_hook, code, wp, lp);

    const DWORD vk = k->vkCode;
    const bool down = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);

    // Fast reject: most keys in games (W, A, D, Space, 1-9, E, R, F, etc.) hit this single branch and exit immediately.
    if (vk == g_vk) {
        if (down) {
            if ((HintMods() & g_mods) == g_mods && SyncModKeys() == g_mods) {
                if (!g_swallowing) PostMessageW(g_target, WM_LITESHOT_TRIGGER, 0, 0);
                g_swallowing = true;
                g_comboUsed = (g_mods & (MOD_WIN | MOD_ALT)) != 0;
                return 1;
            }
        } else if (g_swallowing) {
            g_swallowing = false;
            return 1;
        }
        return CallNextHookEx(g_hook, code, wp, lp);
    }

    switch (vk) {
    case VK_LWIN:
        if (down) g_modKeys |= 0x01; else g_modKeys &= ~0x01;
        if (!down && g_comboUsed) { SendDummyKey(); g_comboUsed = KeyDown(VK_RWIN); }
        break;
    case VK_RWIN:
        if (down) g_modKeys |= 0x02; else g_modKeys &= ~0x02;
        if (!down && g_comboUsed) { SendDummyKey(); g_comboUsed = KeyDown(VK_LWIN); }
        break;
    case VK_LSHIFT:
        if (down) g_modKeys |= 0x04; else g_modKeys &= ~0x04;
        break;
    case VK_RSHIFT:
        if (down) g_modKeys |= 0x08; else g_modKeys &= ~0x08;
        break;
    case VK_LCONTROL:
        if (down) g_modKeys |= 0x10; else g_modKeys &= ~0x10;
        break;
    case VK_RCONTROL:
        if (down) g_modKeys |= 0x20; else g_modKeys &= ~0x20;
        break;
    case VK_LMENU:
        if (down) g_modKeys |= 0x40; else g_modKeys &= ~0x40;
        if (!down && g_comboUsed) { SendDummyKey(); g_comboUsed = KeyDown(VK_RMENU); }
        break;
    case VK_RMENU:
        if (down) g_modKeys |= 0x80; else g_modKeys &= ~0x80;
        if (!down && g_comboUsed) { SendDummyKey(); g_comboUsed = KeyDown(VK_LMENU); }
        break;
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

static DWORD WINAPI HookThread(void* ready)
{
    MSG m;
    PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    SyncModKeys();
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
    g_hookError = g_hook ? 0 : GetLastError();
    InterlockedExchange(&g_hookActive, g_hook ? 1 : 0);
    SetEvent((HANDLE)ready);
    if (!g_hook) return 0;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {}
    UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
    InterlockedExchange(&g_hookActive, 0);
    return 0;
}

static bool StartHook()
{
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_swallowing = g_comboUsed = false;
    g_modKeys = 0;
    g_hookError = 0;
    if (ready) g_thread = CreateThread(nullptr, 64 * 1024, HookThread, ready, STACK_SIZE_PARAM_IS_A_RESERVATION, &g_threadId);
    if (!g_thread) g_hookError = GetLastError();
    else WaitForSingleObject(ready, INFINITE);
    if (ready) CloseHandle(ready);
    if (!g_hookError) return true;
    if (g_thread) {
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    return false;
}

HotkeyArmResult HotkeyArm(HWND hwnd, const HotkeySpec* spec, bool takeover, DWORD* win32Error)
{
    HotkeyDisarm(hwnd);
    if (win32Error) *win32Error = 0;

    // 1. Always try pure kernel RegisterHotKey first (0 hooks, 0 threads, 0 gaming overhead).
    if (RegisterHotKey(hwnd, LITESHOT_HOTKEY_ID, spec->mods | MOD_NOREPEAT, spec->vk)) {
        g_registered = true;
        return HK_ARM_OK;
    }
    DWORD err = GetLastError();
    if (win32Error) *win32Error = err;
    if (!takeover) return HK_ARM_TAKEN;

    // 2. Fallback: minimal WH_KEYBOARD_LL hook on a dedicated high-priority thread.
    g_target = hwnd;
    g_mods = spec->mods;
    g_vk = spec->vk;
    if (StartHook()) return HK_ARM_OK;
    if (win32Error) *win32Error = g_hookError;
    return HK_ARM_HOOK_FAILED;
}

void HotkeyDisarm(HWND hwnd)
{
    if (g_registered) UnregisterHotKey(hwnd, LITESHOT_HOTKEY_ID);
    if (g_thread) {
        PostThreadMessageW(g_threadId, WM_QUIT, 0, 0);
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    g_registered = g_swallowing = g_comboUsed = false;
    InterlockedExchange(&g_hookActive, 0);
    g_modKeys = 0;
}

bool HotkeyUsesHook() { return InterlockedCompareExchange(&g_hookActive, 0, 0) != 0; }
bool HotkeyIsArmed() { return g_registered || HotkeyUsesHook(); }

const wchar_t* HotkeyMethodLabel()
{
    return g_registered ? L"Kernel RegisterHotKey (zero hooks)"
         : HotkeyUsesHook() ? L"Minimal fallback hook"
         : L"Inactive";
}
