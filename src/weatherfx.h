#pragma once
#include <windows.h>
#include <string>

class ClockRenderer;

// Weather effects: abstract shapes (clouds, rain, ...) over the wallpaper, below the clock text
// and the desktop icons. Each effect is drawn ONCE (on the renderer's WARP device; clouds, fog and the sun on the CPU, clouds.h
// and sky.h) into a few small composition surfaces; DirectComposition animations then move, scale and fade them
// forever, so DWM does the per-frame work and this process stays asleep. What falls (rain, snow, hail; fall.h)
// is the exception: drawn here at 60 Hz (see SetPaused).
namespace weatherfx {

// Sun: a clear sky. By day a sun, at night a moon and stars.
enum class Kind { None, Clouds, Rain, Snow, Fog, Sun };
enum class Style { Smooth, Paper };   // Paper: flat cut-outs with a soft shadow

struct Params {
    Kind kind = Kind::None;
    Style style = Style::Smooth;
    int width = 0, height = 0;   // the monitor, physical px (the clock window covers it)
    float dpi = 96;
    float opacity = 0.4f;        // the most opaque a shape gets, 0..1
    COLORREF color = RGB(255, 255, 255);   // the shapes' colour (already chosen against the wallpaper)
    bool isDay = true;
    float moon = 0;              // a clear night's moon, 0..1: 0 new, 0.25 half and waxing, 0.5 full, 0.75 half and waning
    bool south = false;          // south of the equator, where the moon's face is upside down (moon is already mirrored)
    float windVx = 0;            // horizontal drift, DIPs per second (+ = to the right)
    float density = 1;           // 1 = normal; scales the number of particles
    bool lightning = false;      // thunderstorm: soft glows in the sky now and then, Paper: a bolt (rain only)
    float flashEvery = 13;       // seconds from one flash to the next, on average (StormFlashes)
    bool icy = false;            // freezing drizzle/rain: paler, slower, heavier drops with ice pellets (rain only)
    bool fine = false;           // drizzle, or snow grains: small and close together (Paper: no difference)
    bool left = false;           // the sun or the moon near the top left corner instead of the right one (a clock is there)
    bool hail = false;           // hailstones in the rain (rain only; Paper: no difference)
    unsigned seed = 1;           // the same seed draws the same scene (self-tests)
};

// Short description for the log and for change detection, e.g. "rain 2560x1440@120 #DDE4F0 a40 w-35 d100".
std::wstring Describe(const Params& p);

// Replaces whatever the clock window `hwnd` shows below its text with the effect in `p`, fading
// it in over fadeSeconds. Kind::None (or a failure) leaves the layer empty. Commits.
bool Show(ClockRenderer& r, HWND hwnd, const Params& p, double fadeSeconds = 1.5);

// A sun stands still, so that a clear day costs nothing: call this as the clock's minute changes and its rays
// turn a little further, once. Does nothing for a window without a sun. Commits.
void Turn(ClockRenderer& r, HWND hwnd);

// Painting a sky of clouds takes from 0.05 s to about half a second (large screen, slow CPU), too long for the
// clock's thread, which shares its input with the desktop. After PaintInBackground the owner asks Ready before
// Show: false means a thread of its own is painting them, and `msg` is posted to `notify` when they are done
// (ask again then). DropUnused, once every window was asked about, frees the clouds nobody is waiting for.
// Without PaintInBackground, or for clouds that aren't painted yet, Show paints them itself.
void PaintInBackground(HWND notify, UINT msg);
bool Ready(const Params& p);
void DropUnused();

// Removes the effect at once and frees its surfaces. Commits.
void Clear(ClockRenderer& r, HWND hwnd);

// Rain, snow and hail are drawn by a thread of their own (60 Hz into a swap chain) rather than animated by DWM:
// paused stops its drawing while the window's effect is out of the tree (ClockRenderer::SetFxShown).
void SetPaused(HWND hwnd, bool paused);
// True once after such a thread's device failed; the owner then rebuilds as for a lost
// composition device (ClockRenderer::ResetDevices).
bool TakeDeviceLost();

}   // namespace weatherfx
