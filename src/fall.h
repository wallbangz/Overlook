#pragma once
#include "clouds.h"
#include "weatherfx.h"

// What falls in the weather effects: raindrops, drizzle, snowflakes, ice pellets and hail (and the Paper
// style's dashes of rain). Their layout, and a small set of pictures painted on the CPU once per scene, with
// no Direct2D here; weatherfx.cpp has the GPU draw every piece from those pictures (fall.hlsl), 60 times a second.
namespace weatherfx {

// One falling piece, in px of the canvas it is drawn on. After t seconds its picture's anchor is at (x + vx t, y + vy t)
// plus the sway, wrapped into its layer's tile. A picture's anchor (a streak's head, a flake's centre) is at (-pic.x, -pic.y).
struct FallPiece {
    size_t pic = 0;                 // which of FallScene::pics it shows
    double x = 0, y = 0, vx = 0, vy = 0;
    struct Sway { double amp = 0, rate = 0, phase = 0; } sway[2];   // amp px, rate rad/s; two unequal ones: it wanders
};
// The pieces of one depth, repeating every tileW x tileH px. The Smooth style's tiles are larger than
// the canvas, so no pattern shows twice.
struct FallLayer { double tileW = 0, tileH = 0; std::vector<FallPiece> pieces; };
struct FallScene {
    std::vector<CloudPicture> pics;
    std::vector<FallLayer> layers;  // far .. near
    size_t Count() const { size_t n = 0; for (auto& l : layers) n += l.pieces.size(); return n; }
};

// What falls in the rain or snow of p on a canvas of w x h px, q of them per screen px.
// light: over a light wallpaper.
FallScene MakeFall(const Params& p, int w, int h, double q, bool light);

}   // namespace weatherfx
