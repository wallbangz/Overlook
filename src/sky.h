#pragma once
#include "clouds.h"

// The pictures of the weather effects' sun, and of the Paper style: flat cut-outs with a soft shadow
// (clouds, sheets of fog, a sun, a moon, stars, lightning). Like clouds.h, painted on the CPU once per
// scene, with no Direct2D or DirectComposition; weatherfx.cpp puts them on screen and moves them.
namespace weatherfx {

COLORREF Mix(COLORREF a, COLORREF b, double t);   // a at 0, b at 1

// One picture of a sky, at q picture px per screen px. It belongs at (cx + pic.x, cy + pic.y).
struct SkySprite {
    CloudPicture pic;
    double q = 1;
    double cx = 0, cy = 0;      // screen px
    int row = 0;                // paper clouds and fog: which row it drifts with, 0 = the far one
    double below = 0;           // a sheet of fog: its last row of pixels goes on this far below it, screen px
    double turn = 0;            // a sun's rays: radians round (cx, cy) at each minute
    bool cog = false;           // ... after which the picture looks the same again
};

// A length the shapes are sized by: 1 on a 1920 x 1080 screen, and not more on a taller one.
double SkyUnit(int w, int h);

// ---- The Smooth style's sun: a bright core in a wide halo, and faint beams. ----
// light: over a light wallpaper. gain: 1 at the default opacity.
std::vector<SkySprite> PaintSoftSun(int w, int h, bool light, double gain);

// The Smooth style's clear night: a moon with a soft glow, among stars. phase: Params::moon; a new moon is
// drawn as a thin crescent.
std::vector<SkySprite> PaintSoftMoon(int w, int h, bool light, double gain, double phase, bool south, unsigned seed);

// ---- Paper ----
// A cut-out: round pieces and bars merged into one shape, flat on (cx, base).
struct PaperShape {
    struct Bar { double x0, y0, x1, y1, r; };   // r: its corners' radius
    double cx = 0;
    int row = 0;
    double lx = 0, ly = 0;                      // the paler face, moved this far to show the edge below
    std::vector<CloudPuff> discs;               // x relative to cx, y from the screen's top, as in Cloud
    std::vector<Bar> bars;                      // likewise
    double x0 = 0, x1 = 0, y0 = 0, y1 = 0;      // what it covers without its shadow, likewise
};

// A sheet of mist: everything below a rolling edge.
struct PaperSheet {
    struct Wave { double turns, height, phase; };   // turns: radians per screen px
    int row = 0;
    double y = 0, rise = 0;                     // the edge's middle, and how far it goes up and down at most, screen px
    Wave waves[4]{};
};
struct PaperFog { std::vector<PaperSheet> sheets; std::vector<PaperShape> wisps; };

constexpr int kPaperCloudRows = 2, kPaperFogRows = 5;   // far .. near; fog: sheets in the even rows, wisps in the odd ones

// The clouds, or the fog, of a sky w x h px that repeats every P px in x; row by row, clouds and wisps left to right.
std::vector<PaperShape> LayOutPaperClouds(int w, int h, double P, double density, Rng& rng);
PaperFog LayOutPaperFog(int w, int h, double P, double density, Rng& rng);

struct PaperTone { COLORREF face, edge; double alpha, shadow; };   // shadow: how dark it is, within alpha
// The tones of a row, from the weather effects' colour `fx` (light: over a light wallpaper). gain: 1 at the
// default opacity.
PaperTone CloudTone(COLORREF fx, bool light, bool storm, int row, double gain);
PaperTone FogTone(COLORREF fx, bool light, int row, double gain);

// shapes[i] of such a sky. Where the next shapes of its row lie over it, it is left out, so a row has one
// opacity throughout; the rows are see-through to each other.
SkySprite PaintPaper(const std::vector<PaperShape>& shapes, size_t i, double P, double unit, const PaperTone& tone);
// One period of a sheet's edge, w x h px screen: from (0, pic.y) on. P is a whole number.
SkySprite PaintPaperSheet(const PaperSheet& sheet, int h, double P, double unit, const PaperTone& tone);

// Two scalloped wheels behind a disc.
std::vector<SkySprite> PaintPaperSun(int w, int h, bool light, double gain);
struct PaperMoonTones {
    COLORREF land, sea, night, stars, glow;   // night: of its dark side
    double halo, sheets, shadow;              // how strong the glow, the two sheets of light behind the moon, and its shadow are
};
// The same in Paper: a flat disc with a clean edge, printed with the moon's face, on two sheets of light, among small stars.
std::vector<SkySprite> PaintPaperMoon(int w, int h, const PaperMoonTones& tone, double alpha, double phase, bool south, unsigned seed);
// A lightning bolt: (cx, cy) is its top.
SkySprite PaintPaperBolt(double unit, COLORREF color);

// ---- A thunderstorm's flashes ----
// `period` seconds of them, to be repeated without end. `every`: seconds from the end of one to the next, on average;
// they are never under kFlashGap apart, the last of a period and the first of the next one included.
constexpr double kFlashGap = 6;
struct Flash { double at, up, down, strength, x; };   // starts at `at`; seconds to its peak and to dark again; strength 0..1; x 0..1 across the screen
struct Storm { double period = 0; std::vector<Flash> flashes; };
Storm StormFlashes(double every, unsigned seed);

}   // namespace weatherfx
