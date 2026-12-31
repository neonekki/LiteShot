// The picture of a monitor in HDR mode, as an SDR image. Direct3D and DXGI load only when such a monitor is grabbed.
#pragma once
#include <windows.h>

// Fills out (w * h pixels) with what mon shows. white: the brightness of SDR white there, 1 = 80 nits.
bool HdrGrab(HMONITOR mon, float white, DWORD* out, int w, int h);

// n pixels of linear scRGB half floats (four per pixel) to sRGB. SDR content keeps its exact colors. Brighter pixels keep
// their hue; when a real part of the picture is brighter (a game, a film), everything above 3/4 of SDR white is
// compressed to make room for it.
void HdrToSdr(const WORD* rgba, SIZE_T n, float white, DWORD* out);
