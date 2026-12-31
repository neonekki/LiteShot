// Internal shared state & module declarations for the LiteShot overlay.
#pragma once
#include "app/overlay.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <oleacc.h>
#include <imm.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <initializer_list>
#include "app/access.h"
#include "app/saveas.h"
#include "app/toolbar.h"
#include "common/log.h"
#include "tools/doc.h"
#include "tools/effect.h"
#include "tools/render.h"
#include "tools/textedit.h"

struct OverlayWindow {
    HWND hwnd;
    const MonitorFrame* frame;
    bool shown;
    float fade;           // 0..1: the dimmed picture over the live screen
    HCURSOR cross;
};

struct View {             // the selection, or what a click would select, as it is on the screen
    bool shown, grips;
    RECT rc;
    float grip;           // 0..1: how far the corner grips have grown
};

enum { GRAB_NONE = 0, GRAB_HANDLE, GRAB_DRAW, GRAB_MOVE, GRAB_SHAPE_HANDLE, GRAB_SELECTION, GRAB_TEXT, GRAB_ITEM };
enum { ON_NONE = 0, ON_CAPTURE, ON_EDIT, ON_FLYOUT };   // the panels that take input, the topmost last

struct OverlayState {
    const MonitorFrame* frames;
    int count;
    const WindowItem* windows;
    int windowCount;
    const Settings* s;
    OverlayWindow win[kMaxMonitors];
    RECT bounds;          // union of all monitors
    HANDLE others;        // signaled when the other monitors' pictures are there, null after that
    OverlayExportFn exportNow;
    void* exportCtx;
    bool exporting;       // exportNow is running (a dialog may be up); input is ignored
    HWND prevForeground;  // the window that had the foreground before the capture
    OverlayAction action;
    bool done;
    bool ready;           // the first picture is on the screen: the bars may come
    double now;           // ms since the start

    int mode;             // MODE_REGION, MODE_WINDOW or MODE_FULLSCREEN
    POINT cursor;         // last known cursor position
    int pick;             // Window mode: the window chosen with the arrow keys, else -1
    bool pressed;         // left button down outside the bars
    bool dragging;        // the press moved past kDragThreshold: region drag
    bool hasSel;
    POINT anchor;         // where the press started
    POINT corner;         // the moving corner
    RECT sel;             // virtual-screen pixels, right and bottom exclusive

    // Annotation.
    Doc doc;
    int tool;             // TOOL_*
    int colorIndex;       // palette index, or paletteCount for the custom color
    DWORD customColor;    // 0xRRGGBB
    int widthPx;          // stroke thickness at 100% scaling
    TextStyle text;       // what new text gets
    Shape live;           // shape being drawn or typed, valid while liveActive
    bool liveActive;
    TextEdit typed;       // the text taking typed characters: live, or a placed one
    int typedIndex;       // that placed text, -1 for a new one
    int picked;           // shape chosen with the Select tool, -1 if none
    Shape before;         // the picked or edited shape as it was before a drag or an edit started
    int grab;             // GRAB_*: what the left button is doing, besides the selection drag
    int handle;           // selection handle 0..7, or the shape handle
    RECT fixedSel;        // the selection when a drag of it started
    POINT grabDelta;      // press point minus the handle point, so a still handle changes nothing
    POINT last;           // last point of a move
    bool record;          // before holds the picked shape from before a slider drag
    RECT dirty;           // annotation area to repaint
    bool caretOn;
    double caretDue;      // when the caret blinks next

    // Bars.
    Panel capture, bar, tip, label;
    Flyout fly;
    bool flyNew;          // opened, or scrolled: lay it out again
    bool flyDown;         // it opens downward
    UiState ui;           // what the bars were laid out for
    RECT barSel;          // the selection the edit bar was placed for
    int side;             // BarBox: where the edit bar is
    int hotOn, hotId;     // item under the pointer
    int downOn, downId;   // item the left button went down on
    int focusOn, focusId; // item with the keyboard focus
    int tipOn, tipId;     // item the tooltip belongs to, or will
    double tipDue;        // when it shows, 0 for never
    float pillFrom, pillTo, pillT;
    double copiedUntil;   // the Copy button says "Copied" until then
    int wheel;            // wheel movement below one notch
    wchar_t typeAhead[LF_FACESIZE];   // letters typed into an open font or size list
    int typeLen;
    double typeTime;      // of the last letter; a pause of 1 s starts over
    bool ateKey;          // OnKey used the key: no character follows

    // On the screen.
    View view;
    RECT glideFrom, glideTo;   // the highlight on its way from window to window
    float glideT, grip;
    RECT seenSel;         // the selection the blurs were painted for
    const MonitorFrame* scene;   // the monitor PanelDraw works on

    // Paint resources.
    HDC bandDC;
    HBITMAP bandBmp;
    HGDIOBJ bandOld;
    DWORD* band;
    int bandW;
    BYTE* mask;           // canvas coverage scratch, one band
    HRGN rgnPaint;        // reused across WM_PAINT / InvalidateView (zero per-frame GDI handle churn)
    HRGN rgnAll;
    HRGN rgnTmp;
    int dim;              // brightness outside the selection, 256 is full

    // Paint cost after the first frame, for the debug log.
    int paints;
    long long paintTicks, paintMaxTicks;
    int dragPaints;
    double dragStart, dragLast, dragGap;
};

extern OverlayState g;
extern Panel* const kPanels[5];
static const wchar_t kClass[] = L"LiteShotOverlay";
static const int kDragThreshold = 3;
static const int kBand = 64;
static const float kFade = 83, kMove = 167;

inline int Px(int px, UINT dpi) { return MulDiv(px, (int)dpi, 96); }
inline int Limit(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
inline bool Down(int vk) { return GetKeyState(vk) < 0; }
inline int MonitorIndexAt(POINT p)
{
    for (int i = 0; i < g.count; i++)
        if (PtInRect(&g.frames[i].rc, p)) return i;
    return -1;
}
inline UINT DpiAt(POINT p)
{
    int mi = MonitorIndexAt(p);
    return mi < 0 ? 96 : g.frames[mi].dpi;
}

#ifdef LITESNIP_OVERLAY_TEST
BOOL NoteRect(HWND hwnd, const RECT* r, BOOL erase);
BOOL NoteRgn(HWND hwnd, HRGN rgn, BOOL erase);
inline BOOL OverlayInvalidateRect(HWND hwnd, const RECT* r, BOOL erase) { return NoteRect(hwnd, r, erase); }
inline BOOL OverlayInvalidateRgn(HWND hwnd, HRGN rgn, BOOL erase) { return NoteRgn(hwnd, rgn, erase); }
#else
inline BOOL OverlayInvalidateRect(HWND hwnd, const RECT* r, BOOL erase) { return InvalidateRect(hwnd, r, erase); }
inline BOOL OverlayInvalidateRgn(HWND hwnd, HRGN rgn, BOOL erase) { return InvalidateRgn(hwnd, rgn, erase); }
#endif

// ---- overlay_paint.cpp ----
Panel* PanelOf(int on);
int BarAt(POINT p, const Item** it);
const Item* Focused();
bool ListOpen();
RECT FullscreenTarget(POINT p);
bool Highlight(RECT* r);
bool Finished();
POINT HandlePoint(const RECT& r, int i);
int SelHandleAt(POINT p);
int ShapeCorners(const RECT& r, POINT* out);
RECT ShapeBox(const Shape& sh);
int ShapeHandles(const Shape* sh, POINT* out);
int ShapeHandleAt(POINT p);
int ShapeAt(POINT p);
int TextAt(POINT p);
void PaintRect(const OverlayWindow* w, HDC dc, const RECT& r);
void PaintPanels(int monitor);
void Paint(OverlayWindow* w);
void Invalidate(const RECT& r);
void Refresh();

// ---- overlay_annotate.cpp ----
void DirtyRect(const RECT& r, int from = 0);
void DirtyShape(const Shape* s);
void Unpick();
void InputMethod(bool on);
void CaretMoved();
void OpenText(Shape* s, int index);
void CloseText();
void CommitText();
void DiscardLive();
int StrokeWidth(POINT p);
int FontPx(POINT p);
void SetTool(int tool);
DWORD CurrentColor();
Shape* StyleTarget();
void AdoptStyle(const Shape* sh);
void Pick(int i);
void ApplyStyle(Shape* sh, bool color, bool width);
void ApplyText(Shape* sh);
// Applies f to the style target, as one undo step.
template <class F> inline void Restyle(F f)
{
    Shape* sh = StyleTarget();
    if (!sh) return;
    if (g.typed.text) {   // committing the text makes the step
        f(sh);
        CaretMoved();
        return;
    }
    Shape was;
    if (!ShapeCopy(&was, sh)) return;
    f(sh);
    DocModify(&g.doc, g.picked, &was);
}
void RestyleText();
void SetColor(int index);
void SetWidth(int w);
void Undo(bool redo);
void SelectRect(const RECT& r);
void ClearSelection();
inline void CloseFlyout() { g.fly.p.up = false; }
void SetMode(int mode);
void Opacity(OverlayWindow* w, float a);
void Finish(OverlayAction a);
void FillResult(OverlayResult* out);
void PaintNow();
void Act(OverlayAction a);

// ---- overlay_bars.cpp ----
UiState Ui();
void Notify(DWORD event, int on, int id);
void SetFocusItem(int on, int id);
void OpenFlyout(int kind, int opener);
void PickRow(int row);
void Press(int id);
void TakeCustomColor();
void DragItem(int id, POINT p);
void Targets();
bool Tick(float ms);
DWORD UntilDue();

// ---- overlay_input.cpp ----
void OnMouseDown(POINT p, bool twice);
void GrabUp(POINT p);
void OnMouseMove(POINT p);
void OnMouseUp(POINT p);
void OnChar(wchar_t ch);
void OnKey(HWND hwnd, WPARAM vk);
void OnWheel(int delta);
void OnRightClick(POINT p);
HCURSOR CursorFor(POINT p);

// ---- overlay_win.cpp ----
void OnDisplayChange();
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
bool Setup(const OverlayInput* in);
bool MakeWindow(int i);
