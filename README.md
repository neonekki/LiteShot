<div align="center">

<img src="res/icon/logo.png" alt="LiteShot" width="84" />

# LiteShot

**A tiny, single-process, trayless Windows screenshot & annotation tool built for zero gaming overhead.**

[![Release](https://img.shields.io/github/v/release/neonekki/LiteShot?style=flat-square&color=0078D4)](https://github.com/neonekki/LiteShot/releases/latest)
[![Platform](https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-0078D4?style=flat-square)](https://github.com/neonekki/LiteShot/releases/latest)
[![Binary Size](https://img.shields.io/badge/binary-~430%20KB-2ea44f?style=flat-square)](#why-liteshot)
[![Idle RAM](https://img.shields.io/badge/idle%20RAM-~180%20KB-2ea44f?style=flat-square)](#why-liteshot)
[![Zero Bloat](https://img.shields.io/badge/runtime-native%20C%2B%2B20%20%2F%20Win32-555?style=flat-square)](#architecture)

[Download Latest Release](https://github.com/neonekki/LiteShot/releases/latest) · [Features](#features) · [Settings & CLI](#usage--cli) · [Build](#build-from-source)

</div>

---

## Why LiteShot?

Most screenshot tools ship Electron/WebView runtimes, sit in your system tray with 50–150 MB of RAM, or hook every keystroke with heavy callbacks. **LiteShot** is a single **~430 KB** static C++20/Win32 executable with zero external DLLs, zero tray icon, and zero WinRT/toast bloat.

| | LiteShot |
|---|---|
| **Processes** | **1 exe, 1 process** (hotkey listener, Settings UI, and capture overlay) |
| **Idle RAM** | **~180 KB** working set (`0.0%` CPU when idle) |
| **System tray** | **None** — runs silently on a hidden `HWND_MESSAGE` window |
| **Gaming latency** | Kernel `RegisterHotKey` for free shortcuts (**0 hooks**); ultra-minimal zero-syscall-fast-path fallback for `Win+Shift+S` |
| **Startup** | Optional silent boot via `HKCU\...\Run` (`--background`) |
| **Dependencies** | None — static CRT, delay-loaded WIC / DirectWrite / D3D11 / DXGI |

---

## Features

- **Instant frozen-screen capture** — GDI `BitBlt` for SDR monitors + automatic **HDR DXGI duplication & tone-mapping** on HDR displays (no blown-out highlights).
- **Capture modes** — Region, Window (z-order aware, skips click-through game overlays), and Full screen (current monitor or all monitors).
- **Fast CPU-rendered annotation suite** — Pen, Rectangle (outline or filled), Arrow, Text (DirectWrite with caret/selection/emoji support), and **Hide** (irreversible cryptographic SipHash mosaic or visual blur) with full Undo/Redo.
- **Clamped drawing** — Strokes and shape handles stay strictly inside your selected region.
- **No-animation mode** — Optional instant-snap mode (`Disable overlay animations`) for zero fade/slide delay.
- **Built-in native Settings UI** — Dark / Light / OLED Black aware, live keybind recorder with `RegisterHotKey` testing, folder picker, and instant hot-reload.
- **Fast clipboard & export** — Puts `CF_DIBV5` on the clipboard immediately while encoding PNG/JPEG/BMP asynchronously.

---

## Quick Start

1. Download **`LiteShot.exe`** from the [**Latest Release**](https://github.com/neonekki/LiteShot/releases/latest) and put it anywhere (e.g. `C:\Tools\LiteShot.exe`).
2. Double-click **`LiteShot.exe`** to open **LiteShot Settings**:
   - Pick your shortcut (defaults to **`Win+Shift+S`**; switch to `Alt+Shift+S`, `F9`, or `PrintScreen` for pure zero-hook kernel `RegisterHotKey`).
   - Check **"Start silently with Windows (no tray icon)"** if you want it on boot.
   - Click **Save & Apply** and close the window — LiteShot stays running silently in the background.
3. Double-click **`LiteShot.exe`** anytime later to reopen Settings (it reuses the single running process).

---

## Usage & CLI

```text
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

### Hotkey & Gaming Performance

- **Free shortcuts** (`Alt+Shift+S`, `Ctrl+Shift+A`, `F9`, or `PrintScreen` with Windows' PrintScreen capture disabled) use **pure kernel `RegisterHotKey`** — zero hooks, zero extra threads, zero wakeups during typing or gaming.
- **`Win+Shift+S`** is reserved by `explorer.exe` on Windows 10/11, so LiteShot falls back to an ultra-minimal `WH_KEYBOARD_LL` hook on a dedicated `THREAD_PRIORITY_HIGHEST` thread:
  - Modifier state is cached in a single byte — normal typing and `W/A/S/D/Shift+S` gaming execute **zero syscalls** and return immediately.
  - You can disable the fallback anytime in Settings (*"Override Windows shortcuts"*).

---

## Architecture

- **No exceptions, no RTTI, no STL bloat, no WinRT/toasts** — compiled with `/O1 /Os /GL /LTCG` (and `/O2` for per-pixel capture/rasterizer loops).
- **Aggressive delay-loading** — `shell32.dll`, `windowscodecs.dll`, `d3d11.dll`, `dxgi.dll`, `dwrite.dll`, `dwmapi.dll`, `comctl32.dll`, `uxtheme.dll`, `ole32.dll`, and `shlwapi.dll` are never mapped during `--background` startup.
- **Settings** live in plain-text `%APPDATA%\LiteShot\settings.ini` (comments and custom formatting preserved on save).

---

## Build from Source

Requires **Windows x64**, **Visual Studio 2022 (C++ x64 Build Tools)**, **CMake 3.24+**, and **Ninja**:

```cmd
git clone https://github.com/neonekki/LiteShot.git
cd LiteShot
build.cmd
```

This builds `out\LiteShot.exe` and runs both test suites (`liteshot_tests` and `liteshot_overlay_tests`).

---

## License

See [LICENSE](LICENSE).
