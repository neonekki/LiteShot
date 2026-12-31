# LiteShot

Single-process, trayless, zero-hook Windows screenshot and annotation tool extracted and re-optimized from LiteSnip.

## Why LiteShot?

- **1 exe, 1 process**: Everything — the background hotkey listener, the Settings UI, and screen capture — runs inside a single `LiteShot.exe` process.
- **Minimal gaming impact**: Uses kernel `RegisterHotKey` (zero hooks, zero extra threads) for any free shortcut. For Windows-owned shortcuts like `Win+Shift+S`, falls back to an ultra-minimal `WH_KEYBOARD_LL` hook on a dedicated `THREAD_PRIORITY_HIGHEST` thread with zero syscalls on normal typing and WASD/Shift+S gaming and no working-set eviction (so it never page-faults mid-game).
- **No system tray icon**: Runs silently on a hidden message-only window (`HWND_MESSAGE`) when the Settings window is closed. Double-click `LiteShot.exe` anytime to reopen Settings (reuses the running process).
- **Built-in Settings UI**: Native dark/light/OLED-aware settings window with a live keybind recorder (validates `RegisterHotKey` availability on the spot) and every setting from LiteSnip.

## Usage

```
LiteShot.exe                  Start listener & open Settings UI (or focus existing UI)
LiteShot.exe --background     Start silently with no window or tray icon (used at Windows boot)
LiteShot.exe --capture        Take a screenshot immediately
LiteShot.exe --open-ini       Open %APPDATA%\LiteShot\settings.ini in your text editor
LiteShot.exe --reload         Reload settings.ini
LiteShot.exe --startup on     Start silently with Windows sign-in (HKCU Run)
LiteShot.exe --startup off    Remove from Windows sign-in
LiteShot.exe --quit           Stop LiteShot completely
LiteShot.exe --help           Show usage
```

Default hotkey: **`Win+Shift+S`** (uses minimal fallback hook because Windows Explorer owns `Win+Shift+S`; switch to any free shortcut like `Alt+Shift+S`, `F9`, or `PrintScreen` in Settings for pure zero-hook `RegisterHotKey`).

## Build

Requires Visual Studio 2022 (C++ x64 tools), CMake 3.24+, and Ninja:

```cmd
build.cmd
```

Outputs `out\LiteShot.exe` and runs `liteshot_tests` and `liteshot_overlay_tests`.
