// Trayless, zero-hook, single-process resident controller for LiteShot.
// Uses only kernel RegisterHotKey (no WH_KEYBOARD_LL, no DLL injection, no extra threads, no tray icon).
#pragma once
#include <windows.h>

// Ensures %APPDATA%\LiteShot\settings.ini exists (writes embedded default if missing).
bool EnsureSettingsFile();

// Runs the single-process resident controller. If openUi is true, opens the Settings UI immediately
// (or focuses the Settings UI in the already-running instance and exits).
int DaemonRun(const wchar_t* settingsOverride, bool openUi);

// Implemented in main.cpp; runs a capture in-process and releases all capture memory before returning.
int RunCapture(long long t0);

// Status and CLI control helpers.
bool DaemonIsRunning();
int DaemonSendQuit();
int DaemonSendReload();
int DaemonSendOpenUi();
int DaemonSendCapture();
int DaemonSetStartup(bool enable);
bool DaemonIsStartupEnabled();

// In-process notifications from Settings UI to the daemon loop.
void DaemonNotifyReload();
void DaemonNotifyCapture();
void DaemonNotifyQuit();
void DaemonScheduleTrim();
bool DaemonGetActiveHotkey(wchar_t* out, int cch);
const wchar_t* DaemonGetHotkeyMethod();
