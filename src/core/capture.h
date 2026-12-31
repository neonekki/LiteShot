// Screen capture. Everything is in physical pixels: the process is per-monitor DPI aware
// v2, so monitor rectangles and cursor positions are physical virtual-screen coordinates.
#pragma once
#include <windows.h>

// 32-bit BGRX pixels, top-down, stride = w * 4. The fourth byte is undefined: GDI leaves
// it 0. Renderers and encoders treat the image as opaque.
struct Image {
    int w, h;
    DWORD* px;
    HBITMAP dib;        // owner of px when the image is a DIB section, else null (px from VirtualAlloc)
};

bool ImageAlloc(Image* img, int w, int h);   // zero-filled (black)
void ImageFree(Image* img);

struct MonitorFrame {
    RECT rc;            // monitor rectangle in virtual-screen pixels
    UINT dpi;           // effective DPI, 96 = 100%
    bool primary;
    float hdrWhite;     // 0 on an SDR monitor; on an HDR one, how bright SDR white is there (1 = 80 nits)
    HMONITOR mon;
    Image img;          // rc-sized copy of the screen; px is null until it is grabbed, and stays null when that failed
};

const int kMaxMonitors = 16;

// One capture at a time on the whole PC. Null: another process has the screen.
HANDLE CaptureLock();
void CaptureUnlock(HANDLE lock);

// The grab runs on a thread of its own, the monitor under the cursor first, so the overlay can show that one
// while the others are still being grabbed. Call order:
//   1. CaptureStart     fills rc, dpi and primary of every frame at once and starts the thread. Returns the number of
//                       monitors, 0 on failure. *first is the index of the monitor under the cursor
//   2.                  create the windows and fonts meanwhile; show nothing yet
//   3. CaptureWaitFirst waits until frames[*first].img is there. False: it could not be grabbed
//   4.                  show that monitor's window. Take the foreground only after step 5: a change of focus closes
//                       open menus and recolors title bars on monitors that are not grabbed yet
//   5. CaptureOthers    a handle that becomes signaled, and stays so, when every monitor was tried. Wait on it with
//                       MsgWaitForMultipleObjects. Leave out a monitor whose img.px is null
// frames must stay in place until CaptureOthers is signaled.
//
// Frames come out in a fixed order: the primary monitor first, then left to right, then
// top to bottom. Monitor numbers ({monitor}, and the Fullscreen list) follow it.
int CaptureStart(MonitorFrame* frames, int max, bool includeCursor, int* first);
bool CaptureWaitFirst();
HANDLE CaptureOthers();
void CaptureCleanup();

void FramesFree(MonitorFrame* frames, int count);

// Copies the virtual-screen rectangle r out of the frames. Pixels that no monitor covers
// (gaps between monitors of different sizes) are black. Alpha is set to 255.
bool FramesCrop(const MonitorFrame* frames, int count, RECT r, Image* out);

// 1-based index of the frame that holds most of r (the {monitor} file name token).
int FramesBestMonitor(const MonitorFrame* frames, int count, RECT r);
