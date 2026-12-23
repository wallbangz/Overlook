#include "sky.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace weatherfx {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMaxR0 = 192;                      // a cloud's body size in its picture, px (as weatherfx.cpp's kCloudR0)
constexpr double kShadowBlur = 11, kShadowDrop = 7;  // the paper's shadow: how soft and how far below, in units
constexpr int kShadowR = 16, kShadowG = 20, kShadowB = 48;
constexpr double kSunX = 310, kSunY = 150;           // where a sun is, from the top right corner, in units
constexpr double kMoonX = 280, kMoonY = 180, kMoonR = 92, kMoonTilt = -0.85;   // the same for a moon, its radius, and how far its lit side is turned down

uint32_t Bgra(double a, double r, double g, double b) {   // a 0..1; r, g, b already times a, 0..255
    auto c = [](double v) { return (uint32_t)std::clamp(v + 0.5, 0.0, 255.0); };
    return c(a * 255) << 24 | c(r) << 16 | c(g) << 8 | c(b);
}

// a dithered: a slope as gentle as a halo's would show 8-bit steps on a dark wallpaper.
uint32_t Dithered(double a, COLORREF c, Rng& rng) {
    const uint32_t A = (uint32_t)std::clamp(a * 255 + rng.Unit(), 0.0, 255.0);
    auto part = [&](int v) { return (A * v + 127) / 255; };
    return A << 24 | part(GetRValue(c)) << 16 | part(GetGValue(c)) << 8 | part(GetBValue(c));
}

// A piecewise linear curve through (at, value) points.
struct Stop { double at, value; };
template <size_t N> double Along(const Stop (&stops)[N], double x) {
    if (x <= stops[0].at) return stops[0].value;
    for (size_t i = 1; i < N; ++i)
        if (x < stops[i].at)
            return std::lerp(stops[i - 1].value, stops[i].value, (x - stops[i - 1].at) / (stops[i].at - stops[i - 1].at));
    return stops[N - 1].value;
}

double Cover(double d, double q) { return std::clamp(0.5 - d * q, 0.0, 1.0); }   // of a pixel d screen px outside an outline
double Shade(double d, double blur) { return 0.5 * std::erfc(d / (blur * 1.4142135623730951)); }   // a blurred outline

// How far (x, y) is outside a shape, screen px (< 0 inside; x relative to its cx).
double Outside(const PaperShape& s, double x, double y) {
    double d = 1e9;
    for (const CloudPuff& c : s.discs) d = std::min(d, std::hypot(x - c.x, y - c.y) - c.r);
    for (const PaperShape::Bar& b : s.bars) {
        const double qx = std::abs(x - (b.x0 + b.x1) / 2) - (b.x1 - b.x0) / 2 + b.r,
                     qy = std::abs(y - (b.y0 + b.y1) / 2) - (b.y1 - b.y0) / 2 + b.r;
        const double e = std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0) - b.r;
        d = std::min(d, e);
    }
    return d;
}

void Measure(PaperShape& s) {
    s.x0 = s.y0 = 1e9; s.x1 = s.y1 = -1e9;
    auto add = [&](double x0, double y0, double x1, double y1) {
        s.x0 = std::min(s.x0, x0); s.x1 = std::max(s.x1, x1);
        s.y0 = std::min(s.y0, y0); s.y1 = std::max(s.y1, y1);
    };
    for (const CloudPuff& c : s.discs) add(c.x - c.r, c.y - c.r, c.x + c.r, c.y + c.r);
    for (const PaperShape::Bar& b : s.bars) add(b.x0, b.y0, b.x1, b.y1);
}

// A picture of one flat shape around (0, 0) with the paper's shadow, `half` screen px to each side.
// outside(x, y): as Outside. inlay(x, y): how much of a second tone, `second`, is on it there, 0..1.
template <class F, class I> CloudPicture Flat(double half, double q, COLORREF color, double alpha, double shadow, double unit, F&& outside,
                                              COLORREF second, I&& inlay) {
    CloudPicture pic;
    pic.w = pic.h = std::max(3, (int)std::ceil(2 * half * q));
    pic.x = pic.y = -pic.w / 2.0 / q;
    pic.px.resize(size_t(pic.w) * pic.h);
    for (int j = 0; j < pic.h; ++j)
        for (int i = 0; i < pic.w; ++i) {
            const double x = pic.x + (i + 0.5) / q, y = pic.y + (j + 0.5) / q, d = outside(x, y);
            const double c = Cover(d, q), s = shadow > 0 ? shadow * Shade(d, kShadowBlur * unit) * (1 - c) : 0;
            // (nothing in the outermost pixels: a turned picture is sampled up to its edge)
            const double a = i && j && i < pic.w - 1 && j < pic.h - 1 ? alpha : 0, in = c > 0 ? inlay(x, y) : 0;
            auto part = [&](int from, int inlaid, int to) { return a * ((from + (inlaid - from) * in) * c + to * s); };
            pic.px[size_t(j) * pic.w + i] = Bgra(a * (c + s), part(GetRValue(color), GetRValue(second), kShadowR),
                                                 part(GetGValue(color), GetGValue(second), kShadowG), part(GetBValue(color), GetBValue(second), kShadowB));
        }
    return pic;
}
template <class F> CloudPicture Flat(double half, double q, COLORREF color, double alpha, double shadow, double unit, F&& outside) {
    return Flat(half, q, color, alpha, shadow, unit, outside, color, [](double, double) { return 0.0; });
}

// Fills a square picture's inner circle, clear all round: pixel(x, y, r), all from -1 to 1 across it.
template <class F> void Round(CloudPicture& pic, F&& pixel) {
    for (int j = 0; j < pic.h; ++j)
        for (int i = 0; i < pic.w; ++i) {
            const double x = (i + 0.5) / pic.w * 2 - 1, y = (j + 0.5) / pic.h * 2 - 1, r = std::hypot(x, y);
            if (r < 1 - 2.0 / pic.w) pic.px[size_t(j) * pic.w + i] = pixel(x, y, r);
        }
}

}   // namespace

COLORREF Mix(COLORREF a, COLORREF b, double t) {
    auto m = [t](int from, int to) { return (BYTE)std::lround(from + (to - from) * t); };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

double SkyUnit(int w, int h) { return std::min((double)w, h * 16.0 / 9) / 1920; }

std::vector<SkySprite> PaintSoftSun(int w, int h, bool light, double gain) {
    const double u = SkyUnit(w, h);
    const COLORREF c = light ? RGB(255, 200, 92) : RGB(255, 212, 142), core = Mix(c, RGB(255, 255, 255), light ? 0.62 : 0.3);
    std::vector<SkySprite> out(2);
    for (SkySprite& s : out) {   // the beams, and the halo with the core over them
        const double R = (&s == &out[0] ? 280 : 500) * u;
        const int side = std::max(16, (int)std::min(2 * R, 640.0));   // (nothing in it is sharp)
        s.q = side / (2 * R);
        s.cx = w - kSunX * u; s.cy = kSunY * u;
        s.pic.w = s.pic.h = side;
        s.pic.x = s.pic.y = -R;
        s.pic.px.resize(size_t(side) * side);
    }
    out[0].turn = 0.14;

    // Eleven beams of uneven strength, fading in from the core and out again.
    constexpr int kEdges = 22;
    Rng rng(20);
    double strength[kEdges + 1];
    for (int i = 0; i < kEdges; ++i) strength[i] = i % 2 ? 0 : 0.35 + 0.65 * rng.Unit();
    strength[kEdges] = strength[0];
    static constexpr Stop kBeam[] = { { 0, 0 }, { 0.17, 0.6 }, { 0.29, 1 }, { 0.55, 0.42 }, { 1, 0 } };
    static constexpr Stop kHalo[] = { { 0, 0.96 }, { 0.075, 0.9 }, { 0.105, 0.58 }, { 0.14, 0.36 }, { 0.24, 0.17 },
                                      { 0.42, 0.07 }, { 0.7, 0.018 }, { 1, 0 } };
    // Gold muddies a pale blue sky where it is thin: on a light wallpaper the halo stays close to the sun.
    static constexpr Stop kLightHalo[] = { { 0, 0.96 }, { 0.075, 0.92 }, { 0.105, 0.6 }, { 0.14, 0.36 }, { 0.2, 0.17 },
                                           { 0.3, 0.06 }, { 0.42, 0.015 }, { 0.55, 0 }, { 1, 0 } };
    const double beams = (light ? 0.10 : 0.075) * gain, halo = (light ? 1 : 0.88) * gain;
    Round(out[0].pic, [&](double x, double y, double r) {
        const double at = (std::atan2(y, x) / (2 * kPi) + 0.5) * kEdges;
        const int k = std::min((int)at, kEdges - 1);
        return Dithered(std::min(beams * Along(kBeam, r), 1.0) * std::lerp(strength[k], strength[k + 1], at - k), c, rng);
    });
    Round(out[1].pic, [&](double, double, double r) {
        return Dithered(std::min(halo * (light ? Along(kLightHalo, r) : Along(kHalo, r)), 1.0), Mix(core, c, std::clamp((r - 0.075) / 0.03, 0.0, 1.0)), rng);
    });
    return out;
}

// Each cloud is a few discs standing side by side on a straight base. A far row of small ones, higher up,
// and a near row of bigger ones. The whole outline stays on the screen, or they read as slabs hanging
// from its top edge.
std::vector<PaperShape> LayOutPaperClouds(int w, int h, double P, double density, Rng& rng) {
    // Each disc: how far along the base, and its radius, both in body sizes.
    static constexpr struct { double x, r; } kShapes[4][6] = {
        { { -1.35, 0.52 }, { -0.62, 0.86 }, { 0.28, 1.12 }, { 1.12, 0.66 }, { 1.7, 0.4 } },
        { { -1.6, 0.42 }, { -0.95, 0.72 }, { -0.05, 1 }, { 0.85, 0.84 }, { 1.55, 0.5 } },
        { { -1.1, 0.6 }, { -0.2, 1.05 }, { 0.8, 0.74 }, { 1.45, 0.44 } },
        { { -1.75, 0.46 }, { -1.05, 0.78 }, { -0.1, 0.94 }, { 0.7, 1.1 }, { 1.5, 0.7 }, { 2.1, 0.42 } },
    };
    const double u = SkyUnit(w, h), V = std::min(w, h);
    std::vector<PaperShape> out;
    for (int row = 0; row < kPaperCloudRows; ++row) {
        const bool back = row == 0;
        const int n = std::clamp((int)std::lround((back ? 7 : 6) * density * P / (2880 * u)), 2, 60);
        for (int i = 0; i < n; ++i) {
            PaperShape s;
            s.row = row;
            s.cx = (i + 0.5 + rng.Range(-0.25, 0.25)) / n * P;
            const double r0 = (back ? 62 : 92) * u * rng.Range(0.8, 1.25);
            double base = V * (back ? rng.Range(0.10, 0.20) : 0.165 + 0.10 * rng.Unit() * density);
            const double flip = rng.Unit() < 0.5 ? -1 : 1;
            s.lx = -0.10 * r0; s.ly = -0.16 * r0;
            const auto& shape = kShapes[(i * 3 + row) % 4];
            double tall = 0;
            for (const auto& d : shape) tall = std::max(tall, 2 * d.r * r0);
            base = std::max(base, tall + 8 * u);   // a big one hangs lower rather than lose its top
            double left = 1e9, right = -1e9, low = 0;   // the ends' centres, and the smaller end's height
            for (const auto& d : shape) {
                if (d.r <= 0) continue;
                const double x = flip * d.x * r0, r = d.r * r0;
                if (s.discs.empty() || r < low) low = r;
                left = std::min(left, x); right = std::max(right, x);
                s.discs.push_back({ x, base - r, r });
            }
            s.bars.push_back({ left, base - low, right, base, 0 });   // fills in between the discs' feet
            Measure(s);
            out.push_back(std::move(s));
        }
    }
    return out;
}

// Three sheets of mist, one before the other, each with a gently rolling top edge; and between them, just
// above the edges, wisps: two thin round-ended bars each.
PaperFog LayOutPaperFog(int w, int h, double P, double density, Rng& rng) {
    static constexpr double kDepth[] = { 0.31, 0.213, 0.116 };        // how much of the screen each sheet covers
    static constexpr struct { int waves; double part; } kWaves[] = { { 2, 0.40 }, { 3, 0.32 }, { 5, 0.19 }, { 8, 0.09 } };
    const double u = SkyUnit(w, h), across = P / (2880 * u), thicker = std::sqrt(std::clamp(density, 0.5, 1.6));
    PaperFog out;
    for (int i = 0; i < 3; ++i) {
        PaperSheet s;
        s.row = 2 * i;
        s.y = h * (1 - kDepth[i] * thicker);
        s.rise = 38 * u;
        for (size_t k = 0; k < std::size(s.waves); ++k)
            s.waves[k] = { 2 * kPi * std::max(1L, std::lround(kWaves[k].waves * across)) / P, kWaves[k].part * s.rise, rng.Range(0, 2 * kPi) };
        out.sheets.push_back(s);
        if (i == 2) break;
        const int n = std::clamp((int)std::lround(3 * across), 2, 30);
        const double t = (i ? 32 : 26) * u;
        for (int k = 0; k < n; ++k) {
            PaperShape b;
            b.row = 2 * i + 1;
            b.cx = (k + 0.5 + rng.Range(-0.18, 0.18)) / n * P;
            b.ly = -0.16 * t;
            const double y = s.y - (i ? 36 : 58) * u + rng.Range(-6, 6) * u, side = rng.Unit() < 0.5 ? -1 : 1;
            for (int bar = 0; bar < 2; ++bar) {   // one a little below the other, and out to the other side
                const double half = rng.Range(150, 260) * u, at = (bar ? side : -side) * rng.Range(90, 150) * u, top = y + bar * t * 1.4 - t / 2;
                b.bars.push_back({ at - half, top, at + half, top + t, t / 2 });
            }
            Measure(b);
            out.wisps.push_back(std::move(b));
        }
    }
    return out;
}

// On a dark wallpaper the paper is darker than the smooth clouds, so the clock over it stays easy to read;
// on a light one it is nearly white, and its shadow and edge draw it.
PaperTone CloudTone(COLORREF fx, bool light, bool storm, int row, double gain) {
    const COLORREF white = RGB(255, 255, 255), black = RGB(0, 0, 0);
    PaperTone t{};
    if (light) {
        t.face = Mix(fx, white, storm ? 0.28 : 0.78);
        t.edge = Mix(t.face, fx, storm ? 0.5 : 0.32);
    } else {
        t.face = Mix(fx, black, storm ? 0.50 : 0.30);
        t.edge = Mix(t.face, black, 0.36);
    }
    t.alpha = std::min((light ? 0.72 : 0.5) * (row ? 1 : 0.72) * gain, 0.95);
    t.shadow = light ? 0.30 : 0.5;
    return t;
}

PaperTone FogTone(COLORREF fx, bool light, int row, double gain) {
    const int sheet = row / 2;   // a wisp is a little denser than the sheet behind it
    PaperTone t{};
    t.face = Mix(fx, RGB(255, 255, 255), light ? 0.72 : 0.2);
    t.edge = Mix(t.face, light ? fx : RGB(0, 0, 0), 0.25);
    t.alpha = std::min((light ? 0.40 + 0.06 * sheet : 0.13 + 0.01 * sheet) * (row % 2 ? 1.15 : 1) * gain, 0.9);
    t.shadow = light ? 0.25 : 0.5;
    return t;
}

SkySprite PaintPaper(const std::vector<PaperShape>& shapes, size_t i, double P, double unit, const PaperTone& tone) {
    const PaperShape& s = shapes[i];
    SkySprite out;
    out.row = s.row; out.cx = s.cx;
    double r0 = 1;
    for (const CloudPuff& d : s.discs) r0 = std::max(r0, d.r);
    const double q = out.q = std::min(1.0, kMaxR0 / r0), blur = kShadowBlur * unit, drop = kShadowDrop * unit;

    // The shapes after it in its row lie over it: the nearest ones, round the end of the period too.
    struct Over { const PaperShape* s; double dx; };
    std::vector<Over> over;
    size_t first = i, count = 1;
    while (first > 0 && shapes[first - 1].row == s.row) { --first; ++count; }
    while (first + count < shapes.size() && shapes[first + count].row == s.row) ++count;
    for (size_t k = 1; k <= 3 && k < count; ++k) {
        const size_t at = i - first + k;
        const PaperShape& o = shapes[first + at % count];
        over.push_back({ &o, o.cx - s.cx + (at >= count ? P : 0) });
    }

    const double pad = 3 * blur + 2 / q;
    const double left = s.x0 - pad, top = std::max(s.y0 - pad, -2.0 / q), bottom = s.y1 + drop + pad;
    CloudPicture& pic = out.pic;
    pic.w = std::max(3, (int)std::ceil((s.x1 + pad - left) * q)); pic.h = std::max(3, (int)std::ceil((bottom - top) * q));
    pic.x = left; pic.y = top;
    pic.px.assign(size_t(pic.w) * pic.h, 0);
    for (int py = 1; py < pic.h - 1; ++py) {
        const double y = top + (py + 0.5) / q;
        for (int px = 1; px < pic.w - 1; ++px) {
            const double x = left + (px + 0.5) / q, d = Outside(s, x, y);
            const double body = Cover(d, q);
            const double shadow = body < 1 ? tone.shadow * Shade(Outside(s, x, y - drop), blur) * (1 - body) : 0;
            double a = tone.alpha * (body + shadow);
            if (a * 255 < 0.5) continue;
            for (const Over& o : over)
                if (x - o.dx > o.s->x0 - 1 && x - o.dx < o.s->x1 + 1) a *= 1 - Cover(Outside(*o.s, x - o.dx, y), q);
            const double k = a / (body + shadow);   // (what is left of tone.alpha)
            const double face = body > 0 ? Cover(Outside(s, x - s.lx, y - s.ly), q) : 0;
            auto part = [&](int edge, int lit, int dark) { return k * ((edge + (lit - edge) * face) * body + dark * shadow); };
            pic.px[size_t(py) * pic.w + px] = Bgra(a, part(GetRValue(tone.edge), GetRValue(tone.face), kShadowR),
                                                   part(GetGValue(tone.edge), GetGValue(tone.face), kShadowG),
                                                   part(GetBValue(tone.edge), GetBValue(tone.face), kShadowB));
        }
    }
    return out;
}

SkySprite PaintPaperSheet(const PaperSheet& s, int h, double P, double unit, const PaperTone& tone) {
    const double blur = kShadowBlur * unit, drop = kShadowDrop * unit, edge = 8 * unit;   // how much of the edge shows
    const int top = (int)std::floor(s.y - s.rise - 3 * blur), bottom = (int)std::ceil(s.y + s.rise + 1.2 * edge) + 2;
    SkySprite out;
    out.row = s.row;
    out.below = std::max(h - bottom, 1);
    CloudPicture& pic = out.pic;
    pic.w = std::max(3, (int)std::lround(P)); pic.h = bottom - top;
    pic.x = 0; pic.y = top;
    pic.px.resize(size_t(pic.w) * pic.h);
    for (int px = 0; px < pic.w; ++px) {
        const double x = px + 0.5;
        double at = s.y, slope = 0;
        for (const auto& v : s.waves) { at += v.height * std::sin(v.turns * x + v.phase); slope += v.height * v.turns * std::cos(v.turns * x + v.phase); }
        const double across = 1 / std::sqrt(1 + slope * slope);   // from a distance straight down to one across the edge
        for (int py = 0; py < pic.h; ++py) {
            const double d = (at - (top + py + 0.5)) * across;
            const double body = Cover(d, 1), face = Cover(d + edge * across, 1);
            const double shadow = body < 1 ? tone.shadow * Shade(d + drop * across, blur) * (1 - body) : 0;
            auto part = [&](int rim, int lit, int dark) { return tone.alpha * ((rim + (lit - rim) * face) * body + dark * shadow); };
            pic.px[size_t(py) * pic.w + px] = Bgra(tone.alpha * (body + shadow), part(GetRValue(tone.edge), GetRValue(tone.face), kShadowR),
                                                   part(GetGValue(tone.edge), GetGValue(tone.face), kShadowG),
                                                   part(GetBValue(tone.edge), GetBValue(tone.face), kShadowB));
        }
    }
    return out;
}

std::vector<SkySprite> PaintPaperSun(int w, int h, bool light, double gain) {
    // Each wheel moves on by one scallop a minute, the two against each other. As big as the Smooth style's
    // sun: the disc as its core, the wheels as the bright part of its halo.
    static constexpr struct { double r; int scallops; double depth, turns, alpha; } kWheels[] = {
        { 124, 14, 6, 1, 0.20 }, { 90, 12, 5, -1, 0.34 }, { 55, 0, 0, 0, 0.80 },
    };
    const double u = SkyUnit(w, h);
    std::vector<SkySprite> out;
    for (const auto& c : kWheels) {
        SkySprite s;
        s.cx = w - kSunX * u; s.cy = kSunY * u;
        const double half = (c.r + c.depth + 3 * kShadowBlur) * u + 2;
        s.q = std::min(1.0, 512 / half);   // at most 1024 px a side
        s.pic = Flat(half, s.q, light ? RGB(238, 176, 84) : RGB(240, 190, 112), std::min(c.alpha * (light ? 1 : 0.8) * gain, 0.95),
                     light ? 0.25 : 0.4, u, [&](double x, double y) {
            const double r = std::hypot(x, y);
            if (!c.scallops) return r - c.r * u;
            // How far beyond the outline along the radius, times the outline's slope there.
            const double at = std::atan2(y, x) * c.scallops, edge = (c.r + c.depth * std::cos(at)) * u;
            const double slope = c.depth * u * c.scallops * std::sin(at) / std::max(r, 1.0);
            return (r - edge) / std::sqrt(1 + slope * slope);
        });
        if (c.scallops) { s.turn = c.turns * 2 * kPi / c.scallops; s.cog = true; }
        out.push_back(std::move(s));
    }
    return out;
}

// How much of a moon is lit, and from where.
struct Moonlight { double x, y, inner; };   // towards its lit side; and where along that way the light ends: 1 none of it is lit, 0 half, -1 all
Moonlight LitBy(double phase) {
    const double round = std::max(2 * kPi * std::min(phase, 1 - phase), 35 * kPi / 180);   // how far from the sun it is seen; never quite new
    return { (phase < 0.5 ? 1 : -1) * std::cos(kMoonTilt), -std::sin(kMoonTilt), std::cos(round) };
}

// The moon's seas: darker patches, roughly where the real ones are; each x, y and radius in moon radii. (x, y): in
// moon radii too. How much of the bright land they leave there, 1 = all of it; their shores are uneven.
double Land(double x, double y) {
    static constexpr double kSeas[][3] = { { -0.30, -0.46, 0.34 }, { 0.22, -0.40, 0.24 }, { 0.40, -0.12, 0.25 }, { 0.72, -0.28, 0.12 }, { 0.62, 0.12, 0.20 },
                                           { -0.64, -0.12, 0.30 }, { -0.60, 0.16, 0.24 }, { -0.50, 0.44, 0.16 }, { -0.20, 0.34, 0.26 }, { 0.00, -0.10, 0.20 } };
    const double sx = x + 0.07 * std::sin(6.3 * y + 1.1) + 0.035 * std::sin(15 * y + 4 * x), sy = y + 0.07 * std::sin(5.7 * x + 0.4) + 0.035 * std::sin(13 * x - 5 * y);
    double land = 1;
    for (const auto& s : kSeas) {
        const double dx = (sx - s[0]) / s[2], dy = (sy - s[1]) / s[2];
        land *= 1 - 0.8 * std::exp(-1.3 * (dx * dx + dy * dy));
    }
    return land;
}

// The same in Paper: how far (x, y) is outside the seas, in moon radii (< 0 in one). Round pieces that grow together
// where they nearly touch, and two that stand alone.
double PaperSeas(double x, double y) {
    static constexpr double kSeas[][3] = { { -0.27, -0.45, 0.26 }, { 0.20, -0.40, 0.17 }, { 0.37, -0.13, 0.20 }, { 0.58, 0.13, 0.13 }, { 0.04, -0.16, 0.10 },
                                           { -0.58, -0.12, 0.24 }, { -0.50, 0.12, 0.18 }, { -0.21, 0.27, 0.18 }, { 0.72, -0.34, 0.09 }, { -0.50, 0.47, 0.10 } };
    constexpr double kGrow = 0.06;
    double grown = 0;
    for (const auto& s : kSeas) grown += std::exp((s[2] - std::hypot(x - s[0], y - s[1])) / kGrow);
    return -kGrow * std::log(std::max(grown, 1e-30));
}

// The stars of a clear night: star(sprite, r, strength) paints one of radius r px. The same in both styles.
template <class F> std::vector<SkySprite> Stars(int w, int h, unsigned seed, F&& star) {
    const double u = SkyUnit(w, h), V = std::min(w, h);
    std::vector<SkySprite> out;
    Rng rng(seed ^ 0x57A2u);
    const int stars = std::clamp((int)std::lround(30 * w / (1920 * u)), 12, 90);
    for (int i = 0; i < stars; ++i) {
        SkySprite s;
        s.cx = rng.Range(0.01, 0.99) * w;
        const double y = rng.Unit(), k = rng.Unit();
        s.cy = V * (0.02 + 0.5 * y * rng.Unit());   // more of them higher up
        if (std::hypot(s.cx - (w - kMoonX * u), s.cy - kMoonY * u) < 170 * u) continue;   // the moon's place
        star(s, std::max((1.6 + 2.2 * k) * u, 1.0), 0.45 + 0.45 * rng.Unit());
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<SkySprite> PaintPaperMoon(int w, int h, COLORREF color, COLORREF starColor, double alpha, double phase, unsigned seed) {
    const double u = SkyUnit(w, h);
    std::vector<SkySprite> out = Stars(w, h, seed, [&](SkySprite& s, double r, double strength) {
        s.pic = Flat(r + 2, 1, starColor, alpha * strength, 0, u, [&](double x, double y) { return std::hypot(x, y) - r; });
    });
    SkySprite moon;
    moon.cx = w - kMoonX * u; moon.cy = kMoonY * u;
    const double R = kMoonR * u, half = R + 3 * kShadowBlur * u + 2;
    moon.q = std::min(1.0, 256 / half);
    const Moonlight sun = LitBy(phase);
    // A crescent is what a second circle leaves of the disc: rounder than the real edge of the light, which gives
    // it its horns. From a half moon on, the edge is the real one, half an ellipse, with the rest of the disc
    // just showing behind it.
    const double in = std::max(sun.inner, 0.01), cut = (in < 0.34 ? 0.292 / in : 0.86 + (in - 0.34) * 0.25) * R, at = in * R - cut;
    const double behind = 0.24 * std::clamp((0.3 - sun.inner) / 0.3, 0.0, 1.0);
    if (behind > 0) {
        SkySprite rest = moon;
        rest.pic = Flat(R + 2, moon.q, color, alpha * behind, 0, u, [&](double x, double y) { return std::hypot(x, y) - R; });
        out.push_back(std::move(rest));
    }
    const COLORREF seaTone = RGB(GetRValue(color) * 39 / 50, GetGValue(color) * 39 / 50, GetBValue(color) * 41 / 50);
    const double seas = std::clamp((0.45 - sun.inner) / 0.3, 0.0, 1.0);   // none on a crescent: they would look like nicks in it
    moon.pic = Flat(half, moon.q, color, alpha, 0.25, u, [&](double x, double y) {
        const double disc = std::hypot(x, y) - R;
        if (sun.inner > 0) return std::max(disc, cut - std::hypot(x - at * sun.x, y - at * sun.y));
        const double along = (x * sun.x + y * sun.y) / R, across = (x * sun.y - y * sun.x) / R, deep = std::max(-sun.inner, 0.01);
        if (along >= 0) return disc;
        const double f = std::hypot(across, along / deep), g = std::hypot(across, along / (deep * deep));
        return f * (f - 1) / g * R;
    }, seaTone, [&](double x, double y) {   // the seas are cut out of it: a darker sheet below, in the shadow of their upper edge
        const double cover = seas > 0 ? seas * Cover(PaperSeas(x / R, y / R) * R, moon.q) : 0;
        return cover > 0 ? cover * (0.72 + 0.28 * Shade(-PaperSeas(x / R, y / R - 0.035) * R, 0.04 * R)) : 0;
    });
    out.push_back(std::move(moon));
    return out;
}

std::vector<SkySprite> PaintSoftMoon(int w, int h, bool light, double gain, double phase, unsigned seed) {
    const double u = SkyUnit(w, h);
    const COLORREF face = light ? RGB(255, 255, 255) : RGB(244, 240, 228), glow = light ? RGB(255, 255, 255) : RGB(176, 196, 240),
                   shaded = light ? RGB(168, 182, 204) : RGB(128, 140, 172);
    Rng rng(seed ^ 0x3005u);
    std::vector<SkySprite> out = Stars(w, h, seed, [&](SkySprite& s, double r, double strength) {   // points with a small glow
        const double half = 3.2 * r + 1;
        s.pic.w = s.pic.h = std::max(3, (int)std::ceil(2 * half));
        s.pic.x = s.pic.y = -s.pic.w / 2.0;
        s.pic.px.resize(size_t(s.pic.w) * s.pic.h);
        Round(s.pic, [&](double, double, double at) {
            const double d = at * s.pic.w / 2 / r;   // in radii
            return Dithered(std::min((0.9 * std::exp(-2.2 * d * d) + 0.12 * std::exp(-0.6 * d * d)) * strength * gain, 1.0), glow, rng);
        });
    });

    // The glow round it.
    const double R = kMoonR * u;
    SkySprite halo;
    const double reach = 4 * R;
    const int side = std::max(16, (int)std::min(2 * reach, 480.0));   // (nothing in it is sharp)
    halo.q = side / (2 * reach);
    halo.cx = w - kMoonX * u; halo.cy = kMoonY * u;
    halo.pic.w = halo.pic.h = side;
    halo.pic.x = halo.pic.y = -reach;
    halo.pic.px.resize(size_t(side) * side);
    const Moonlight sun = LitBy(phase);
    const double full = std::clamp(-sun.inner, 0.0, 1.0);   // from half to full, it glows all round
    Round(halo.pic, [&](double x, double y, double r) {   // brightest along the lit edge, and only round the disc
        const double off = r * reach / R - 1, facing = r > 0 ? 0.5 + 0.5 * (x * sun.x + y * sun.y) / r : 0.5;
        const double fade = std::clamp((1 - r) / 0.6, 0.0, 1.0), strength = std::lerp(0.12 + 0.88 * facing * facing, 1.0, full) * fade;
        const double at = off > 0 ? 0.75 * std::exp(-4.5 * off) + 0.25 * std::exp(-1.1 * off) : std::exp(9 * off);
        return Dithered(std::min((light ? 0.55 : 0.30) * gain * at * strength, 0.9), glow, rng);
    });
    out.push_back(std::move(halo));

    // A ball lit from one side: the edge of the light soft, and the rest of the disc just showing.
    SkySprite moon;
    moon.cx = w - kMoonX * u; moon.cy = kMoonY * u;
    const double half = R + 2;
    moon.q = std::min(1.0, 256 / half);
    moon.pic.w = moon.pic.h = std::max(3, (int)std::ceil(2 * half * moon.q));
    moon.pic.x = moon.pic.y = -moon.pic.w / 2.0 / moon.q;
    moon.pic.px.resize(size_t(moon.pic.w) * moon.pic.h);
    // Softer at a half moon than where the light ends near the rim.
    const double soft = 0.02 + 0.26 * std::min({ 1.0, 1.5 * (1 + sun.inner), 2.5 * (1 - sun.inner) });
    Round(moon.pic, [&](double x, double y, double) {
        const double px = moon.pic.w / 2.0 / moon.q;   // (to screen px)
        const double X = x * px / R, Y = y * px / R, r = std::hypot(X, Y);
        const double cover = Cover((r - 1) * R, moon.q);
        if (cover <= 0) return 0u;
        const double along = X * sun.x + Y * sun.y, across = X * sun.y - Y * sun.x;
        double day = std::clamp((along - sun.inner * std::sqrt(std::max(1 - across * across, 0.0))) / soft, 0.0, 1.0);
        day = day * day * (3 - 2 * day);
        const double a = std::lerp(light ? 0.16 : 0.05, light ? 0.95 : 0.92, day) * gain;
        return Dithered(std::min(a, 0.97) * cover, Mix(face, shaded, 0.36 * (1 - Land(X, Y)) * day), rng);
    });
    out.push_back(std::move(moon));
    return out;
}

SkySprite PaintPaperBolt(double unit, COLORREF color) {
    static constexpr double kPoints[][2] = { { 18, 0 }, { -34, 96 }, { -4, 92 }, { -40, 196 }, { 52, 70 }, { 16, 74 }, { 50, 0 } };
    constexpr int kN = (int)std::size(kPoints);
    const double k = 1.15 * unit, midX = 6 * k, midY = 98 * k;
    SkySprite s;
    const double half = 98 * k + 3 * kShadowBlur * unit;
    s.q = std::min(1.0, 256 / half);
    s.pic = Flat(half, s.q, color, 1, 0.3, unit, [&](double x, double y) {
        // Distance to the nearest edge, negative inside (an odd number of edges to one side).
        x += midX; y += midY;
        double best = 1e18;
        bool in = false;
        for (int i = 0, j = kN - 1; i < kN; j = i++) {
            const double ax = kPoints[j][0] * k, ay = kPoints[j][1] * k, bx = kPoints[i][0] * k, by = kPoints[i][1] * k;
            const double t = std::clamp(((x - ax) * (bx - ax) + (y - ay) * (by - ay)) / ((bx - ax) * (bx - ax) + (by - ay) * (by - ay)), 0.0, 1.0);
            const double dx = x - ax - t * (bx - ax), dy = y - ay - t * (by - ay);
            best = std::min(best, dx * dx + dy * dy);
            if ((ay > y) != (by > y) && x < ax + (y - ay) / (by - ay) * (bx - ax)) in = !in;
        }
        return in ? -std::sqrt(best) : std::sqrt(best);
    });
    s.pic.x += midX; s.pic.y += midY;   // from its middle to its top
    return s;
}

Storm StormFlashes(double every, unsigned seed) {
    Storm out;
    out.period = std::max(97.0, 7 * every + 6);   // (97: prime-ish, so it doesn't line up with the cloud drift)
    Rng rng(seed ^ 0x7C3Fu);
    double t = rng.Range(3, 9);   // the first one soon, however rare they are
    const double first = t;
    while (true) {
        Flash f{ t, 0.08, 0, rng.Range(0.36, 0.60), 0 };
        f.down = rng.Range(0.35, 0.55);
        f.x = rng.Range(0.1, 0.9);
        const double end = t + f.up + f.down;
        if (end + kFlashGap > out.period + first || end > out.period - 0.5) break;
        out.flashes.push_back(f);
        t = end + std::max(every * rng.Range(6 / 13.0, 20 / 13.0), kFlashGap);
    }
    return out;
}

}   // namespace weatherfx
