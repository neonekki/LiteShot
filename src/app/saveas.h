// Save As: the Windows file dialog, shown over the frozen screen while the overlay stays
// open. The shell's dialog code loads only when the user asks for it.
#pragma once
#include <windows.h>
#include "common/settings.h"
#include "core/capture.h"
#include "core/filename.h"

enum SaveAsResult { SAVEAS_SAVED, SAVEAS_CANCELLED, SAVEAS_FAILED };

// Asks for a file name and writes img there. The format follows the chosen extension
// (png, jpg, jpeg, bmp); an unknown one uses the chosen file type. folder: in, the folder
// to open in (empty for the [saving] folder); out, the folder saved to. outPath gets the
// file. Failures are reported to the user here.
SaveAsResult SaveAsDialog(HWND owner, const Settings& s, const Image& img, const NameTokens& tokens,
                          wchar_t folder[MAX_PATH], wchar_t outPath[MAX_PATH]);

// Both in main.cpp. NotifyUser reports a failure: over the frozen screen as a message box, else as a notification.
void NotifyUser(const wchar_t* title, const wchar_t* fmt, ...);
const wchar_t* ErrorText(DWORD error);   // Windows' words for it, valid until the next call
