// Pixels for the blur tool: a mosaic or a blurred copy of the captured screen.
//
// The effect reads through a PixelSource: the screen plus the annotations drawn before the
// blur (DrawShapes in render.h), so the overlay and the export compute the same pixels.
// Results are cached per source, revision, rectangle, mode and strength, because the
// overlay repaints the same shape many times. A source may call EffectGet from its Read
// (a blur under a blur); the entry being filled is skipped meanwhile.
#pragma once
#include <windows.h>
#include "tools/canvas.h"

// Effect pixels of r: a w * h buffer, w = r width, owned by the cache. Valid until the next
// EffectGet or EffectReset. Null when the source or memory fails or r is empty. Mosaic blocks
// count from grid, one fixed point of the screen, so clipping r does not move them. owner names the
// shape: a new rectangle for the same owner reuses its buffer, so a drag does not fill the cache.
const DWORD* EffectGet(const PixelSource* src, RECT r, POINT grid, int mode, int strength,
                       const void* owner = nullptr);

const int kMosaicMargin = 64;   // how far around r a mosaic reads, inside the source's bounds

// Frees every cached buffer. Call when the source changes or goes away.
void EffectReset();

// The effect itself, on a w * h buffer in place. BLUR_MOSAIC: blocks of strength + 4 pixels, see
// effect.cpp for why nothing can be read back from them. BLUR_GAUSSIAN: three box passes of radius
// strength / 2 in each direction. A blur can be undone. Edges repeat the outermost pixels.
// gx, gy: how far the buffer's top left is past the block grid's origin.
bool EffectApply(DWORD* px, int w, int h, int mode, int strength, int gx = 0, int gy = 0);
