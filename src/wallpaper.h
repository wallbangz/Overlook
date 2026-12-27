#pragma once
#include <windows.h>
#include <string>

#include <vector>

struct WallpaperSample {
    double lightness = 0;      // mean perceived lightness, CIE L* (0..100)
    double r = 0, g = 0, b = 0; // mean colour, linear-light sRGB (0..1)
    double lightLo = 0, lightHi = 0;   // L* of the darkest and brightest tenth of the area (10th/90th percentile)
};

// CIE L* (0..100) of a linear-light luminance Y (0..1).
double LStar(double Y);
// Linear light (0..1) of an sRGB-encoded value c (0..1): an 8-bit channel v is SrgbToLinear(v / 255.0).
double SrgbToLinear(double c);
// Fills lightLo/lightHi from the L* of every sample point (reorders `l`).
void SetLightSpread(std::vector<double>& l, WallpaperSample& out);

// Where Windows puts the top of a picture `h` high that fills a screen `mh` high (Fill), px from the screen's top: what
// doesn't fit is cut off a third at the top and two thirds at the bottom (measured on Windows 11), not half and half.
inline double FillTop(double mh, double h) { return (mh - h) / 3; }

// Samples the desktop wallpaper inside `region` (physical screen pixels, PerMonitorV2
// coordinates) on the monitor whose full rect is `monitorRect`. Honours the wallpaper
// position mode (fill/fit/stretch/tile/center/span) and the solid background colour.
// Caches the decoded image (one per file, shared by the monitors that show it); cheap to call every
// minute. Returns false if it can't tell.
// With the worker running (the clock), it never waits: it answers from what the worker found, and
// false for a monitor the worker hasn't looked at yet (asking it to). Without it (the tools, the
// screensaver), it asks Explorer and decodes on the calling thread, which needs COM.
// dim (0..1): the wallpaper darkened by that much first (sRGB values scaled by 1 - dim), as the
// screensaver shows it.
bool SampleWallpaper(const RECT& monitorRect, const RECT& region, WallpaperSample& out, double dim = 0);

// The clock: a thread of its own asks Explorer what each monitor shows and decodes the pictures (a
// call into Explorer has no timeout, and the clock's windows share input with the desktop). It posts
// `msg` to `notify` after each look it was asked for: wParam 1 if what a monitor shows changed (or is
// known for the first time), lParam the tags of the requests it answers.
void StartWallpaperWorker(HWND notify, UINT msg);
void StopWallpaperWorker();   // waits for it at most a second
// Asks the worker to look at these monitors (requests made before it gets to them merge). fresh: ask
// Explorer even if it answered recently (a sign the wallpaper changed); otherwise it checks the file's
// stamp and asks again only every few minutes. waitForNewMs: keep asking, every 50 ms, until a
// monitor's file is a different one, for up to this long (Windows names a new image a moment after
// its new wallpaper layer appears).
void RefreshWallpaper(const std::vector<RECT>& monitors, bool fresh, DWORD waitForNewMs = 0, LPARAM tag = 0);
// The worker has an answer for the monitor (always true without the worker).
bool WallpaperKnown(const RECT& monitorRect);
// Asks for the monitors and waits until the worker has looked at them, for at most timeoutMs, and only the
// first time each is asked for: later calls don't wait. False if one is still unknown.
bool WaitForWallpaper(const std::vector<RECT>& monitors, DWORD timeoutMs);

// Forgets what Explorer said each monitor shows (file, position, colour), so it is asked again. With
// the worker, the old answers stay in use until the new ones come. Call on every sign the wallpaper
// may have changed (SPI_SETDESKWALLPAPER, a new wallpaper layer, the Themes folder, a display or
// settings change); it is also re-asked every few minutes.
void InvalidateWallpaperInfo();

// The image the desktop shows on that monitor (empty = solid colour only), its position mode
// (DESKTOP_WALLPAPER_POSITION) and the colour around it. Like SampleWallpaper, from the worker when it
// runs, else asked on the calling thread (needs COM). For --preview.
bool WallpaperFile(const RECT& monitorRect, std::wstring& path, int& position, COLORREF& bg);

// The same plus what drawing it needs: the monitor's rect as the desktop reports it and the union
// of all of them (span and tile start from its top-left). Needs COM. For the screensaver.
struct WallpaperInfo {
    std::wstring path;      // empty = solid colour only
    int position = 4;       // DESKTOP_WALLPAPER_POSITION
    COLORREF bg = 0;
    RECT monitor{}, virtualRect{};
};
bool WallpaperScene(const RECT& monitorRect, WallpaperInfo& out);

// SampleWallpaper over a scene taken earlier by WallpaperScene, whatever the desktop shows now (the
// screensaver draws its backdrop once, so its text colour must be judged against that same image).
bool SampleWallpaperScene(const WallpaperInfo& scene, const RECT& region, WallpaperSample& out, double dim = 0);
