// Encoding, clipboard and file output. No UI here: every function returns a result code
// and the caller decides how to show it.
#pragma once
#include <windows.h>
#include "core/capture.h"

// Encoded bytes in an HGLOBAL (movable). The clipboard can take ownership of mem.
struct EncodedImage {
    HGLOBAL mem;
    SIZE_T size;
};

// format: FORMAT_PNG, FORMAT_JPG or FORMAT_BMP from settings.h. Needs COM initialized.
// Returns the failing HRESULT, S_OK on success.
HRESULT EncodeImage(const Image* img, int format, int jpegQuality, EncodedImage* out);
// A PNG of w * h pixels with img in the middle, scaled to fit, at most to twice its size. The rest is transparent.
HRESULT EncodeThumb(const Image* img, int w, int h, EncodedImage* out);
void EncodedFree(EncodedImage* e);

bool ClipboardOpen(HWND owner);   // tries for half a second when another program holds it

// Puts the image on the clipboard. formats: CLIP_PNG and/or CLIP_DIB from settings.h.
// The bitmap is there at once. The PNG takes long to make, so it is only promised: owner must live until it was
// delivered, and answers WM_RENDERFORMAT with ClipboardGivePng (finish.cpp does).
enum ClipResult { CLIP_OK, CLIP_BUSY, CLIP_FAILED };
ClipResult ClipboardPutImage(HWND owner, const Image* img, int formats);
bool ClipboardGivePng(const EncodedImage* png);   // the clipboard must be open. It gets a copy
bool ClipboardMovePng(EncodedImage* png);         // transfers png->mem ownership directly to the clipboard

struct NameTokens;

// Both return ERROR_SUCCESS or a Win32 error, and leave no half-written file behind.
//
// Writes path, replacing an existing file only once the new one is complete.
DWORD SaveReplace(const wchar_t* path, const void* bytes, SIZE_T size);
// Saves bytes as dir\<pattern expanded>.ext and never overwrites. A pattern with {n} gets a free number there; one
// without {n} is used as it is, then with _2, _3 and so on. outPath receives the full path.
DWORD SaveUnique(const wchar_t* dir, const wchar_t* pattern, const NameTokens* tokens,
                 const wchar_t* ext, const void* bytes, SIZE_T size, wchar_t* outPath, int cch);