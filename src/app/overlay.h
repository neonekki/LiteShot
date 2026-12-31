// The frozen-screen overlay: one borderless topmost window per monitor, each showing its
// monitor's frame dimmed, with the selection drawn undimmed on top. Drawn on the CPU.
//
// The capture bar (Region | Window | Full screen, v, close) sits at the top center of the
// monitor under the cursor until something is selected.
//
// Input without a selection:
//   Region mode       drag to select (it can cross monitors)
//   Window mode       hover highlights the window under the cursor, click selects it
//   Full screen mode  hover highlights the monitor (or all, per fullscreen_default_target),
//                     click selects it. The bar's button selects the default target at once
//   drag in any mode  switches to Region and selects the dragged rectangle
//   R, W, F           the three modes
//   arrow keys        Region: a selection in the middle of the monitor, to move and size
//                     with the keyboard. Window: the next window; Enter selects it
//
// With a finished selection the edit bar appears next to it, and the selection can be
// resized at its whole border. The arrow keys move it by 1 px, with Ctrl by 10 px;
// with Shift they move its right and bottom edges. Inside the selection:
//   Pen, Rectangle, Arrow, Hide   drag to draw; Shift makes a square, or snaps the arrow to 45 degrees
//   Text              click to place, or on a placed text to edit it. Enter or a click elsewhere
//                     finishes, Shift+Enter starts a line, Esc drops the change
//   Select            click a shape to pick it, drag to move, drag its handles to resize,
//                     Delete removes it; the bar's color and thickness restyle it. Dragging an empty
//                     spot moves the selection, a double-click there confirms
//   V P B A T U       Select, Pen, Rectangle, Arrow, Text, Hide;  1..6 colors;  mouse wheel width
//   Ctrl+Z, Ctrl+Y (or Ctrl+Shift+Z)   undo, redo
//   Ctrl+C            copy
//   Ctrl+S            save to the configured folder; with Shift, Save as
//   Delete            removes the picked shape, else the selection
// Tab and Shift+Tab walk through the bars, the arrow keys too once a button has the focus;
// Enter and Space press it. Esc closes an open menu or drops the typed text, else cancels.
// Right-click finishes the text, else unpicks, else clears the selection, else cancels.
//
// Annotations stay when the selection changes; they are shown and exported clipped to it.
// When the monitors change while the overlay is open, a finished selection is copied.
#pragma once
#include <windows.h>
#include "common/settings.h"
#include "core/capture.h"
#include "core/winlist.h"
#include "tools/tool.h"

// OVERLAY_CONFIRM (Finish) and OVERLAY_COPY copy; OVERLAY_SAVE saves to the folder and
// copies; OVERLAY_SAVE_AS asks for a file and copies once saved. OVERLAY_DONE: the export
// already ran inside the overlay (Save As, or Copy with close_after_copy=false).
enum OverlayAction { OVERLAY_CANCEL = 0, OVERLAY_CONFIRM, OVERLAY_COPY, OVERLAY_FAILED, OVERLAY_SAVE, OVERLAY_DONE,
                     OVERLAY_SAVE_AS };

struct OverlayResult;
// Exports while the overlay stays on screen: Save As (the dialog shows over the frozen
// screen) and Copy when close_after_copy is false. now holds the selection and shapes at
// this moment. Returns true when the overlay should close.
typedef bool (*OverlayExportFn)(OverlayAction action, const OverlayResult* now, void* ctx);

struct OverlayInput {
    const MonitorFrame* frames;
    int count;
    const WindowItem* windows;   // z-order, topmost first, built before the overlay exists
    int windowCount;
    const Settings* settings;
    int startMode;               // MODE_* from settings.h
    DWORD customColor;           // 0xRRGGBB the custom color swatch starts with (state.ini)
    OverlayExportFn exportNow;   // may be null: Save and Copy then always close first
    void* exportCtx;
    TextStyle textStyle;         // the text format bar starts with this (state.ini)
    // For frames whose pictures arrive later. Left at 0, every picture must be there.
    // frames[first] is there once waitFirst returned true: that monitor shows at once. The others show, and the
    // overlay takes the foreground, when the handle others is signaled. A frame without pixels gets no window.
    bool (*waitFirst)();
    int first;
    HANDLE others;
};

struct OverlayResult {
    RECT selection;              // virtual-screen pixels
    int mode;                    // mode when the user finished, for {mode} and state.ini
    DWORD customColor;           // custom color when the user finished, for state.ini
    TextStyle textStyle;         // text format bar values when the user finished, for state.ini
    LARGE_INTEGER shown;         // QPC after the compositor has shown the first overlay window
    int foregroundStep;          // how the overlay got keyboard focus: 1 directly, 2 after an
                                 // injected zero mouse move, 3 by thread-input attach, 0 failed
    const Shape* shapes;         // annotations in drawing order, valid until OverlayDestroy
    int shapeCount;
    int paints;                  // WM_PAINT count and QPC ticks spent in them, for the log
    long long paintTicks, paintMaxTicks;
};

// Creates the windows and runs the message loop until the user finishes. The windows are
// hidden on return but still exist: one of them owns the clipboard data. Call
// OverlayReleaseGraphics before freeing the frames, and OverlayDestroy when the export is done.
OverlayAction OverlayRun(const OverlayInput* in, OverlayResult* out);

HWND OverlayOwnerWindow();
HWND OverlayWindowAt(POINT p);   // the overlay window of the monitor holding p, for dialogs
void OverlayReleaseGraphics();   // frees everything that was needed for drawing
void OverlayDestroy();
