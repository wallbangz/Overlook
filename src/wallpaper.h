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

// Samples the desktop wallpaper inside `region` (physical screen pixels, PerMonitorV2
// coordinates) on the monitor whose full rect is `monitorRect`. Honours the wallpaper
// position mode (fill/fit/stretch/tile/center/span) and the solid background colour.
// Caches the decoded image; cheap to call every minute.
// Must be called on a thread with COM initialised. Returns false if it can't tell.
// dim (0..1): the wallpaper darkened by that much first (sRGB values scaled by 1 - dim), as the
// screensaver shows it.
bool SampleWallpaper(const RECT& monitorRect, const RECT& region, WallpaperSample& out, double dim = 0);

// Drops the decoded images. Not needed for a new wallpaper: each sample compares the file, its
// stamp, position and colour with what was decoded.
void InvalidateWallpaperCache();
// Drops what Explorer said each monitor shows (file, position, colour), so the next sample asks
// again. Call on every sign the wallpaper may have changed (SPI_SETDESKWALLPAPER, a new
// wallpaper layer, the Themes folder, a display or settings change); it is also re-asked every
// few minutes.
void InvalidateWallpaperInfo();

// The image the desktop shows on that monitor (empty = solid colour only), its position mode
// (DESKTOP_WALLPAPER_POSITION) and the colour around it. Needs COM. For --preview.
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
