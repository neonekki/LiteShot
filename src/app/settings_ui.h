// Lightweight modeless Win32 Settings UI for LiteShot (runs inside the single LiteShot.exe process).
#pragma once
#include <windows.h>

// Opens (or focuses) the modeless Settings window.
void SettingsUiOpen(const wchar_t* settingsOverride);

// Closes the Settings window if open and frees its GDI resources.
void SettingsUiClose();

// Handles keybind recording, Escape, and Tab navigation inside the daemon message loop.
// Returns true if the message was consumed.
bool SettingsUiPreTranslate(MSG* msg);

// Refreshes the status subtitle (e.g. after settings reload).
void SettingsUiRefreshStatus();
