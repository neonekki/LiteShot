// The end of a capture. The clipboard gets the picture at once; the PNG for it, the file and the small picture for the
// notification are made on a thread of their own, while the screen is free again and the next capture may start.
#pragma once
#include <windows.h>
#include "common/settings.h"
#include "core/capture.h"
#include "core/export.h"
#include "core/filename.h"

struct FinishResult {
    ClipResult clip;
    bool rescued;             // the clipboard failed, so the picture was saved although nobody asked for that
    bool saved;
    HRESULT error;            // why it was not saved, S_OK when it was or when it was not asked for
    wchar_t path[MAX_PATH];   // the file; the folder when error is set
};
typedef void (*FinishDone)(const FinishResult& r);

// Copies img, and saves it to the [saving] folder when save is set. saved: the file it already went to (Save As), or
// null. Takes img over. s must stay in place. Needs a thread with a message loop: done is called from there.
void FinishStart(Image* img, const Settings* s, bool save, const wchar_t* saved, const NameTokens& tokens, FinishDone done);

// Runs messages until everything FinishStart began is done.
void FinishWait();
