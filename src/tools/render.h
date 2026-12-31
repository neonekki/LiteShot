// Draws annotation shapes into a finished image, for export.
#pragma once
#include "core/capture.h"
#include "tools/tool.h"

// img holds the virtual-screen rectangle that starts at origin; shapes are clipped to it.
// Alpha stays as it is. Returns false when any shape could not be drawn as it should be: img may then show
// what a blur was meant to hide, so it must not be copied or saved.
bool RenderShapes(const Shape* shapes, int count, Image* img, POINT origin);

// Draws the shapes that touch c->clip, in order. c->source is the captured screen. A blur
// shape reads that screen with the shapes before it drawn in, so it blurs paint, boxes and
// text under it as well. Shapes after a blur draw over it.
void DrawShapes(const Shape* shapes, int count, Canvas* c);

// Draws s on top of below[0..count): the live shape over the finished ones.
void DrawShapeOver(const Shape* s, const Shape* below, int count, Canvas* c);
