// What every bar, menu and label of the overlay is painted with: the shared look, DirectWrite text, acrylic made
// from the frozen screen, soft shadows, and Layer, a finished picture that a repaint only blends in.
//
// Everything runs on the CPU. dwrite.dll loads at the first text, after the first frame is on the screen.
#pragma once
#include <windows.h>
#include "appearance.h"
#include "tools/canvas.h"

extern LiteLook g_look;

// ---- text and icons

enum UiFont { UI_TEXT, UI_STRONG, UI_ICON };      // Segoe UI Variable, the same in semibold, Segoe Fluent Icons
enum { UI_LEFT, UI_CENTER, UI_RIGHT };

// Sizes are in pixels at 100% scaling. face: a font family instead of Segoe UI Variable.
int UiWidth(const wchar_t* text, float size, UiFont font, UINT dpi);
// One line, centered in the height of r, with "..." when it does not fit. argb: a color of the shared table.
void UiText(Canvas* c, const wchar_t* text, RECT r, float size, UiFont font, UINT dpi, unsigned argb, int align,
            const wchar_t* face = nullptr);
void UiFree();

// ---- pixels

void DimRow(DWORD* dst, const DWORD* src, int n, int k);            // src * k / 256
void FillBox(DWORD* px, int stride, const RECT& r, DWORD rgb, int alpha);   // r in pixels of px
// Fills the coverage built on c with a color of the shared table, at k times its opacity.
void FillArgb(Canvas* c, unsigned argb, float k = 1.0f);

// A cubic bezier from 0,0 to 1,1, as in CSS. PLAN.md has the curves.
float Ease(float t, float x1, float y1, float x2, float y2);
inline float EaseEnter(float t) { return Ease(t, 0, 0, 0, 1); }
inline float EaseMove(float t) { return Ease(t, .55f, .55f, 0, 1); }

// ---- layers

struct Layer {
    RECT box;            // the panel, virtual-screen pixels
    RECT full;           // with its shadow
    DWORD* px;           // full in size, premultiplied
    DWORD* plate;        // box in size: the empty panel
    SIZE_T cap, plateCap;
};

// Composes the frozen screen, dimmed and with the annotations, for r (at most kSceneRows rows, inside one monitor).
// Returns r's first pixel; *stride is in pixels.
typedef const DWORD* (*SceneFn)(const RECT& r, int* stride);
const int kSceneRows = 32;

RECT LayerFull(const RECT& box, UINT dpi);       // box plus the room of its shadow
// Gives l its place and its empty background: acrylic over what the scene shows there, or the solid color.
bool LayerPlate(Layer* l, const RECT& box, const RECT& monitor, UINT dpi, bool acrylic, bool lite, SceneFn scene);
// Starts the panel's content: c draws on an opaque copy of the plate. LayerEnd then cuts the corners and adds the
// outline and the shadow. depth: 16 for panels, 8 for tooltips and labels.
bool LayerBegin(Layer* l, Canvas* c);
void LayerEnd(Layer* l, UINT dpi, int radius, int depth);
// Blends the part of l, moved down by dy, that falls into r. px is r's first pixel. alpha 0..256.
void LayerBlend(const Layer* l, DWORD* px, int stride, const RECT& r, int alpha, int dy);
void LayerFree(Layer* l);
void PanelShutdown();                            // the buffers every layer shares
