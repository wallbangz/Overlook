#include "sky.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace weatherfx {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMaxR0 = 192;                      // a cloud's body size in its picture, px (as weatherfx.cpp's kCloudR0)
constexpr double kMaxBankScale = 1.5;               // a bank of fog's picture px per unit: they are long, and would take over 50 MB at 4K
constexpr double kShadowBlur = 11, kShadowDrop = 7;  // the paper's shadow: how soft and how far below, in units
constexpr int kShadowR = 16, kShadowG = 20, kShadowB = 48;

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
        const double merge = s.melt > 0 ? std::max(s.melt - std::abs(d - e), 0.0) / s.melt : 0;
        d = std::min(d, e) - merge * merge * s.melt / 4;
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
    for (const PaperShape::Bar& b : s.bars) add(b.x0 - s.melt / 4, b.y0 - s.melt / 4, b.x1 + s.melt / 4, b.y1 + s.melt / 4);
}

// A picture of one flat shape around (0, 0) with the paper's shadow, `half` screen px to each side.
// outside(x, y): as Outside.
template <class F> CloudPicture Flat(double half, double q, COLORREF color, double alpha, double shadow, double unit, F&& outside) {
    CloudPicture pic;
    pic.w = pic.h = std::max(3, (int)std::ceil(2 * half * q));
    pic.x = pic.y = -pic.w / 2.0 / q;
    pic.px.resize(size_t(pic.w) * pic.h);
    for (int j = 0; j < pic.h; ++j)
        for (int i = 0; i < pic.w; ++i) {
            const double d = outside(pic.x + (i + 0.5) / q, pic.y + (j + 0.5) / q);
            const double c = Cover(d, q), s = shadow > 0 ? shadow * Shade(d, kShadowBlur * unit) * (1 - c) : 0;
            // (nothing in the outermost pixels: a turned picture is sampled up to its edge)
            const double a = i && j && i < pic.w - 1 && j < pic.h - 1 ? alpha : 0;
            auto part = [&](int from, int to) { return a * (from * c + to * s); };
            pic.px[size_t(j) * pic.w + i] = Bgra(a * (c + s), part(GetRValue(color), kShadowR),
                                                 part(GetGValue(color), kShadowG), part(GetBValue(color), kShadowB));
        }
    return pic;
}

}   // namespace

COLORREF Mix(COLORREF a, COLORREF b, double t) {
    auto m = [t](int from, int to) { return (BYTE)std::lround(from + (to - from) * t); };
    return RGB(m(GetRValue(a), GetRValue(b)), m(GetGValue(a), GetGValue(b)), m(GetBValue(a), GetBValue(b)));
}

double SkyUnit(int w, int h) { return std::min((double)w, h * 16.0 / 9) / 1920; }

std::vector<SkySprite> PaintSoftSun(int w, int h, bool light, double gain) {
    const double u = SkyUnit(w, h), R = 500 * u;
    const int side = std::max(16, (int)std::min(2 * R, 640.0));   // (nothing in it is sharp)
    const COLORREF c = light ? RGB(255, 244, 206) : RGB(255, 212, 142), core = Mix(c, RGB(255, 255, 255), light ? 0.35 : 0.3);
    std::vector<SkySprite> out(2);
    for (SkySprite& s : out) {
        s.q = side / (2 * R);
        s.cx = w - 310 * u; s.cy = 150 * u;
        s.pic.w = s.pic.h = side;
        s.pic.x = s.pic.y = -R;
        s.pic.px.resize(size_t(side) * side);
    }
    out[0].turn = 0.14;   // the beams, behind the halo

    // Eleven beams of uneven strength, fading in from the core and out again.
    constexpr int kEdges = 22;
    Rng rng(20);
    double strength[kEdges + 1];
    for (int i = 0; i < kEdges; ++i) strength[i] = i % 2 ? 0 : 0.35 + 0.65 * rng.Unit();
    strength[kEdges] = strength[0];
    static constexpr Stop kBeam[] = { { 0, 0 }, { 0.1, 0.6 }, { 0.2, 1 }, { 0.5, 0.4 }, { 1, 0 } };
    static constexpr Stop kHalo[] = { { 0, 0.96 }, { 0.075, 0.9 }, { 0.105, 0.58 }, { 0.14, 0.36 }, { 0.24, 0.17 },
                                      { 0.42, 0.07 }, { 0.7, 0.018 }, { 1, 0 } };
    const double beams = (light ? 0.34 : 0.10) * gain, halo = (light ? 1 : 0.88) * gain;
    for (int j = 0; j < side; ++j)
        for (int i = 0; i < side; ++i) {
            const double x = (i + 0.5) / side * 2 - 1, y = (j + 0.5) / side * 2 - 1, r = std::hypot(x, y);
            if (r >= 1 - 2.0 / side) continue;   // (clear all round)
            const double at = (std::atan2(y, x) / (2 * kPi) + 0.5) * kEdges;
            const int k = std::min((int)at, kEdges - 1);
            const size_t px = size_t(j) * side + i;
            out[0].pic.px[px] = Dithered(std::min(beams * Along(kBeam, r), 1.0) * std::lerp(strength[k], strength[k + 1], at - k), c, rng);
            out[1].pic.px[px] = Dithered(std::min(halo * Along(kHalo, r), 1.0), Mix(core, c, std::clamp((r - 0.075) / 0.03, 0.0, 1.0)), rng);
        }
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

// Three rows of long round-ended banks, each two or three bars deep, low on the screen.
std::vector<PaperShape> LayOutPaperFog(int w, int h, double P, double density, Rng& rng) {
    static constexpr struct { double y, thick, length; } kRows[kPaperFogRows] = { { 0.69, 36, 560 }, { 0.80, 48, 760 }, { 0.92, 64, 980 } };
    const double u = SkyUnit(w, h);
    std::vector<PaperShape> out;
    for (int row = 0; row < kPaperFogRows; ++row) {
        const auto& L = kRows[row];
        const int n = std::clamp((int)std::lround(5 * density * P / (2880 * u)), 2, 40);
        for (int i = 0; i < n; ++i) {
            PaperShape s;
            s.row = row;
            s.cx = (i + 0.5 + rng.Range(-0.2, 0.2)) / n * P;
            const double t = L.thick * u, half = L.length * u / 2 * rng.Range(0.8, 1.2);
            const double y = h * (L.y + rng.Range(-0.02, 0.02)), side = rng.Unit() < 0.5 ? -1 : 1;
            s.lx = 0; s.ly = -0.16 * t; s.melt = 1.2 * t;
            const int bars = 2 + (int)(rng.Unit() * 2);
            for (int b = 0; b < bars; ++b) {   // the middle bar longest, the others out to either side
                const double len = half * (b == 1 ? 1.0 : rng.Range(0.55, 0.75)), at = b == 1 ? 0 : side * (b ? -1 : 1) * half * rng.Range(0.1, 0.3);
                const double top = y + (b - 1) * t * 0.86;
                s.bars.push_back({ at - len, top, at + len, top + t, t / 2 });
            }
            Measure(s);
            out.push_back(std::move(s));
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
    PaperTone t{};
    t.face = Mix(fx, RGB(255, 255, 255), light ? 0.72 : 0.2);
    t.edge = Mix(t.face, light ? fx : RGB(0, 0, 0), 0.25);
    t.alpha = std::min((light ? 0.44 + 0.10 * row : 0.16 + 0.05 * row) * gain, 0.9);
    t.shadow = light ? 0.25 : 0.5;
    return t;
}

SkySprite PaintPaper(const std::vector<PaperShape>& shapes, size_t i, double P, double unit, const PaperTone& tone) {
    const PaperShape& s = shapes[i];
    SkySprite out;
    out.row = s.row; out.cx = s.cx;
    double r0 = 1;
    for (const CloudPuff& d : s.discs) r0 = std::max(r0, d.r);
    const double q = out.q = std::min(1.0, s.discs.empty() ? kMaxBankScale / unit : kMaxR0 / r0), blur = kShadowBlur * unit, drop = kShadowDrop * unit;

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

std::vector<SkySprite> PaintPaperSun(int w, int h, bool light, double gain) {
    // Each wheel moves on by one scallop a minute, the two against each other.
    static constexpr struct { double r; int scallops; double depth, turns, alpha; } kWheels[] = {
        { 330, 16, 13, 1, 0.20 }, { 245, 14, 11, -1, 0.34 }, { 158, 0, 0, 0, 0.80 },
    };
    const double u = SkyUnit(w, h);
    std::vector<SkySprite> out;
    for (const auto& c : kWheels) {
        SkySprite s;
        s.cx = w - 220 * u; s.cy = 130 * u;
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

std::vector<SkySprite> PaintPaperMoon(int w, int h, COLORREF color, double alpha, unsigned seed) {
    const double u = SkyUnit(w, h), mx = w - 280 * u, my = 180 * u, V = std::min(w, h);
    std::vector<SkySprite> out;
    Rng rng(seed ^ 0x57A2u);
    const int stars = std::clamp((int)std::lround(30 * w / (1920 * u)), 12, 90);
    for (int i = 0; i < stars; ++i) {
        SkySprite s;
        s.cx = rng.Range(0.01, 0.99) * w;
        const double y = rng.Unit(), k = rng.Unit();
        s.cy = V * (0.02 + 0.5 * y * rng.Unit());   // more of them higher up
        if (std::hypot(s.cx - mx, s.cy - my) < 170 * u) continue;   // the moon's place
        const double r = std::max((1.6 + 2.2 * k) * u, 1.0);
        s.pic = Flat(r + 2, 1, color, alpha * (0.45 + 0.45 * rng.Unit()), 0, u, [&](double x, double yy) { return std::hypot(x, yy) - r; });
        out.push_back(std::move(s));
    }
    SkySprite moon;
    moon.cx = mx; moon.cy = my;
    const double R = 92 * u, half = R + 3 * kShadowBlur * u + 2;
    moon.q = std::min(1.0, 256 / half);
    const double bx = std::cos(-0.85) * 0.52 * R, by = std::sin(-0.85) * 0.52 * R;   // the disc cut out of it
    moon.pic = Flat(half, moon.q, color, alpha, 0.25, u, [&](double x, double y) {
        return std::max(std::hypot(x, y) - R, 0.86 * R - std::hypot(x - bx, y - by));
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

}   // namespace weatherfx
