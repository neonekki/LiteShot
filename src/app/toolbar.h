// The overlay's bars and flyouts, as lists of items: the capture bar (Region, Window, Full screen), the edit bar at a
// finished selection, and what their buttons open. This file knows how they are laid out and what they look like;
// overlay.cpp decides when they show and what a press does.
// Positions are virtual-screen pixels.
#pragma once
#include "app/panel.h"
#include "common/settings.h"
#include "core/capture.h"
#include "tools/tool.h"

// What an item does. The overlay's Press takes these from the mouse, the keyboard and screen readers.
enum {
    UI_NONE = 0,
    UI_REGION, UI_WINDOW, UI_FULL, UI_FULL_MENU, UI_CLOSE,
    UI_MODE_MENU, UI_INK, UI_FONT, UI_FONT_SIZE, UI_BOLD, UI_ITALIC, UI_UNDERLINE,
    UI_UNDO, UI_REDO, UI_SAVE, UI_SAVE_AS, UI_SAVE_MENU, UI_COPY, UI_MORE,
    UI_SPECTRUM, UI_HUE, UI_WIDTH,
    UI_TOOL = 40,        // + TOOL_*
    UI_COLOR = 60,       // + palette index; the palette's count is the custom color
    UI_SCREEN = 80,      // + index: 0 the monitor of the bar, 1..n the monitors, n + 1 all of them
    UI_ROW = 1000,       // + row of the font or size list
    UI_THUMB = -1,       // the list's scroll bar
};

enum Look { LOOK_BUTTON, LOOK_LABEL, LOOK_CHEVRON, LOOK_ACCENT, LOOK_COMBO, LOOK_INK, LOOK_CLOSE, LOOK_ROW, LOOK_COLOR,
            LOOK_SPECTRUM, LOOK_HUE, LOOK_SLIDER, LOOK_LINE };

struct Item {
    int id, look;
    RECT r;
    wchar_t glyph;               // Segoe Fluent Icons, 0 for none
    bool on, off;                // chosen; disabled
    bool opens;                  // opens a flyout
    wchar_t text[LF_FACESIZE];   // shown on the item
    wchar_t name[40];            // for the tooltip and screen readers, when it is not text
    wchar_t keys[24];            // the shortcut, or the second text of a row
    float hot, down;             // 0..1: how far the hover and press colors have faded in
};

const int kMaxItems = 32;

struct Panel {
    bool up;                     // wanted on the screen
    float show, alpha;           // 0..1: how far it has moved in, and its opacity
    int from;                    // it moves in from this many pixels lower (negative: higher)
    int monitor;
    UINT dpi;
    RECT box;
    Item items[kMaxItems];
    int count;
    float pill;                  // capture bar: where the accent bar under the chosen mode is, as an x offset
    bool stale, stalePlate;      // the content, or also the background, must be drawn again
    RECT drawn;                  // what it covers on the screen now, at drawnAlpha
    int drawnAlpha;
    Layer layer;
};

// Everything the bars show. Compared as bytes, so clear it before filling it.
struct UiState {
    int mode;                    // MODE_*
    int tool;                    // TOOL_*
    int inkFor;                  // the TOOL_* whose options show: the picked shape's, else the tool
    int colorIndex;              // palette index, or the palette's count for the custom color
    DWORD color, custom;         // 0xRRGGBB
    int width;                   // stroke width at 100%
    TextStyle text;              // face is never empty
    bool canUndo, canRedo, copied;
};

enum { FLY_NONE, FLY_MODES, FLY_SCREENS, FLY_SAVE, FLY_MORE, FLY_INK, FLY_FONTS, FLY_SIZES };

struct Flyout {
    Panel p;
    int kind;                    // FLY_*
    int opener;                  // the item it belongs to
    int room;                    // the free height beside its bar
    int first, rows, total;      // lists: first row shown, rows that fit, all rows
    float hue, sat, val;         // the custom color's place in the picker: 0..360, 0..1, 0..1
};

// Builders lay a panel out with its top left at 0,0; the fades of items that stay are kept. PanelMove places it.
void CaptureBarBuild(Panel* p, const UiState& st, int maxWidth);
void EditBarBuild(Panel* p, const UiState& st, const Settings& s, int maxWidth);
void FlyoutBuild(Flyout* f, const UiState& st, const Settings& s, const MonitorFrame* frames, int count);
void TipBuild(Panel* p, const Item& it);
void SizeBuild(Panel* p, int w, int h);
void PanelMove(Panel* p, int x, int y);

// st: null for tooltips and the size label. focus: the item with the keyboard's focus ring, or UI_NONE.
void PanelDraw(Panel* p, const UiState* st, const Settings& s, const Flyout* f, int focus, bool acrylic, const RECT& monitor,
               SceneFn scene);

const Item* PanelHit(const Panel* p, POINT at);   // null outside its items
const Item* PanelFind(const Panel* p, int id);
const wchar_t* ItemName(const Item& it);
bool ItemFocusable(const Item& it);

// Where the edit bar goes. The monitor: the pointer's when the selection reaches it, else the one that shows most of it.
int BarMonitor(const RECT& sel, const MonitorFrame* frames, int count, POINT pointer);
// size and the result include no shadow. *side: 1 below the selection, -1 above it, 0 inside at its bottom.
RECT BarBox(const RECT& sel, SIZE size, const RECT& monitor, UINT dpi, int position, int* side);
// The size label's place: at the top left of sel, or its bottom left with below. Always on a monitor.
RECT LabelBox(const RECT& sel, SIZE size, const RECT& monitor, UINT dpi, bool below);

const wchar_t* FontAt(int row);                   // the fonts on this PC, sorted
int SizeAt(int row);                              // text sizes, pixels at 100%
int SizeStep(int size, int dir);                  // the next size up (1) or down (-1)
int ListFind(const Flyout* f, const wchar_t* prefix);   // first row that starts with prefix, -1 if none
void ListReveal(Flyout* f, int row);              // scrolls until row shows
RECT ListThumb(const Flyout* f);                  // the scroll bar's thumb, empty when every row fits
void ToolbarFree();

const int kMinStrokeWidth = 1, kMaxStrokeWidth = 64;
float Unit(float v, float lo, float hi);          // where v lies between lo and hi, 0..1
int SliderWidth(float t);                         // 0..1 to a stroke width, finer at the thin end
float SliderPos(int width);
