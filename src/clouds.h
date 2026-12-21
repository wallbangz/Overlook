#pragma once
#include <windows.h>
#include <cstdint>
#include <vector>

// The pictures of the weather effects' clouds and fog: where the clouds sit in the sky, and the pixels, painted
// on the CPU once per scene. No Direct2D or DirectComposition here; weatherfx.cpp puts them on
// screen and moves them.
namespace weatherfx {

// xorshift32: tiny, deterministic across builds (std:: distributions are not), so a seed
// always draws the same scene in self-tests.
struct Rng {
    uint32_t s;
    explicit Rng(unsigned seed) : s((seed ^ 0xA5A5A5A5u) * 0x9E3779B9u) { if (!s) s = 0x6D2B79F5u; Next(); Next(); }
    uint32_t Next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    double Unit() { return (Next() >> 8) * (1.0 / 16777216.0); }          // [0, 1)
    double Range(double a, double b) { return a + (b - a) * Unit(); }
};

struct CloudPuff { double x, y, r; };   // a round swelling of the cloud's mass, relative to (cx, 0), screen px
struct Cloud {
    double cx, base, r0;            // its centre, its flattish base and the size of its body, screen px
    bool ceiling;                   // part of an overcast sky's cover along the top edge
    double x0, x1, y0, y1;          // what it may cover: x relative to cx, y from the screen's top
    double noiseU, noiseV;          // where in the noise it takes its shape from
    std::vector<CloudPuff> puffs;
};

// The clouds of a sky W x H px that repeats every P px in x, back to front. density: 1 = normal.
std::vector<Cloud> LayOutClouds(double W, double H, double P, double density, Rng& rng);

struct CloudPicture {
    int w = 0, h = 0;               // px, cropped to the cloud with a clear pixel all round (0: nothing to see)
    double x = 0, y = 0;            // its top-left corner, screen px: x relative to the cloud's cx, y from the screen's top
    std::vector<uint32_t> px;       // premultiplied BGRA, w x h
};

// Paints the clouds' pictures. Keep one for a scene's clouds: it holds the noise. Paint may run on
// several threads at once.
class CloudPainter {
public:
    CloudPainter();
    // The cloud at q picture px per screen px. lit: the sunlit tops' colour, shade: the underside's;
    // alpha: the densest part's opacity.
    CloudPicture Paint(const Cloud& c, double q, COLORREF lit, COLORREF shade, double alpha) const;
    // A layer of ground fog, w x h px, its left edge continuing its right one: clear at the top,
    // thickening downwards, with an uneven upper edge. aspect: its width over its height on screen;
    // alpha: the densest part's opacity; u, v: where in the noise it takes its shape from.
    CloudPicture PaintFog(int w, int h, double aspect, COLORREF color, double alpha, double u, double v) const;

private:
    static constexpr int kSide = 256;   // the noise repeats every kSide texels both ways
    float Noise(float u, float v) const;
    std::vector<float> noise_;          // several octaves, about -1..1
};

}   // namespace weatherfx
