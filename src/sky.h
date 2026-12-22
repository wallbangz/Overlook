#pragma once
#include "clouds.h"

// The pictures of the weather effects' sun, and of the Paper style: flat cut-outs with a soft shadow
// (clouds, banks of fog, a sun, a moon, stars, lightning). Like clouds.h, painted on the CPU once per
// scene, with no Direct2D or DirectComposition; weatherfx.cpp puts them on screen and moves them.
namespace weatherfx {

COLORREF Mix(COLORREF a, COLORREF b, double t);   // a at 0, b at 1

// One picture of a sky, at q picture px per screen px. It belongs at (cx + pic.x, cy + pic.y).
struct SkySprite {
    CloudPicture pic;
    double q = 1;
    double cx = 0, cy = 0;      // screen px
    int row = 0;                // paper clouds and fog: which row it drifts with, 0 = the far one
    double turn = 0;            // a sun's rays: radians round (cx, cy) at each minute
    bool cog = false;           // ... after which the picture looks the same again
};

// A length the shapes are sized by: 1 on a 1920 x 1080 screen, and not more on a taller one.
double SkyUnit(int w, int h);

// ---- The Smooth style's sun: a bright core in a wide halo, and faint beams. ----
// light: over a light wallpaper. gain: 1 at the default opacity.
std::vector<SkySprite> PaintSoftSun(int w, int h, bool light, double gain);

// ---- Paper ----
// A cut-out: round pieces and bars merged into one shape, flat on (cx, base).
struct PaperShape {
    struct Bar { double x0, y0, x1, y1, r; };   // r: its corners' radius
    double cx = 0;
    int row = 0;
    double lx = 0, ly = 0;                      // the paler face, moved this far to show the edge below
    std::vector<CloudPuff> discs;               // x relative to cx, y from the screen's top, as in Cloud
    std::vector<Bar> bars;                      // likewise
    double melt = 0;                            // rounds the inner corners between the bars, screen px
    double x0 = 0, x1 = 0, y0 = 0, y1 = 0;      // what it covers without its shadow, likewise
};

constexpr int kPaperCloudRows = 2, kPaperFogRows = 3;   // far .. near

// The clouds, or the banks of fog, of a sky w x h px that repeats every P px in x; row by row, left to right.
std::vector<PaperShape> LayOutPaperClouds(int w, int h, double P, double density, Rng& rng);
std::vector<PaperShape> LayOutPaperFog(int w, int h, double P, double density, Rng& rng);

struct PaperTone { COLORREF face, edge; double alpha, shadow; };   // shadow: how dark it is, within alpha
// The tones of a row, from the weather effects' colour `fx` (light: over a light wallpaper). gain: 1 at the
// default opacity.
PaperTone CloudTone(COLORREF fx, bool light, bool storm, int row, double gain);
PaperTone FogTone(COLORREF fx, bool light, int row, double gain);

// shapes[i] of such a sky. Where the next shapes of its row lie over it, it is left out, so a row has one
// opacity throughout; the rows are see-through to each other.
SkySprite PaintPaper(const std::vector<PaperShape>& shapes, size_t i, double P, double unit, const PaperTone& tone);

// Two scalloped wheels behind a disc.
std::vector<SkySprite> PaintPaperSun(int w, int h, bool light, double gain);
// A crescent among small stars.
std::vector<SkySprite> PaintPaperMoon(int w, int h, COLORREF color, double alpha, unsigned seed);
// A lightning bolt: (cx, cy) is its top.
SkySprite PaintPaperBolt(double unit, COLORREF color);

}   // namespace weatherfx
