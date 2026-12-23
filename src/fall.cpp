#include "fall.h"
#include "sky.h"
#include <algorithm>
#include <cmath>

namespace weatherfx {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMaxSlant = 25 * kPi / 180;
constexpr double kStillSlant = 4 * kPi / 180;   // a touch of lean even in still air: dead-vertical reads as scratches
constexpr size_t kPictures = 24;                // per layer: enough that no two neighbours look alike

enum class Look { Streak, Dash, Flake, Blur, Ice };   // Dash: Paper's flat streak; Blur: a flake too near to be in focus

// One depth layer. Lengths in DIPs, speed in DIPs per second, perMP: pieces per million square DIPs.
struct Layer {
    Look look;
    double speed, spread;           // each piece's own speed: speed x (1 -+ spread)
    double length;                  // a streak's, or the blur a pellet's speed draws behind it
    double sizeMin, sizeMax;        // a streak's width, a flake's or a pellet's radius
    double alpha, perMP;
    double sway = 0;                // how far a flake wanders to either side
    int tileW = 0, tileH = 0;       // 0: as large as the canvas
};

// Rain in photos: long, thin, motion-blurred streaks, many faint far ones that read as a haze and a few
// brighter near ones, all leaning a little with the wind.
constexpr Layer kRain[] = {
    { Look::Streak,  900, 0.12, 44, 0.85, 1.15, 0.46, 92 },
    { Look::Streak, 1300, 0.12, 74, 1.20, 1.60, 0.64, 36 },
    { Look::Streak, 1800, 0.12, 118, 1.6, 2.20, 0.84, 11 },
};
// Drizzle: fine drops, short and slow, close together.
constexpr Layer kDrizzle[] = {
    { Look::Streak, 330, 0.15, 11, 0.80, 1.00, 0.62, 240 },
    { Look::Streak, 460, 0.15, 17, 0.95, 1.25, 0.74, 130 },
    { Look::Streak, 620, 0.15, 25, 1.20, 1.50, 0.84,  40 },
};
// Freezing rain and sleet: slower, shorter, heavier drops, and ice pellets among them.
constexpr Layer kSleet[] = {
    { Look::Streak,  560, 0.12, 20, 1.3, 1.7, 0.36, 60 },
    { Look::Ice,     420, 0.20,  6, 1.0, 1.5, 0.75, 46 },
    { Look::Streak,  800, 0.12, 30, 1.8, 2.3, 0.46, 28 },
    { Look::Ice,     600, 0.20,  9, 1.4, 2.0, 0.90, 26 },
    { Look::Streak, 1100, 0.12, 44, 2.2, 3.0, 0.56,  9 },
    { Look::Ice,     800, 0.20, 13, 1.9, 2.7, 1.00, 10 },
};
// Hail, on top of a storm's rain: white stones, each with the short blur of its speed.
constexpr Layer kHail[] = {
    { Look::Ice,  720, 0.15, 12, 1.4, 2.2, 0.85, 28 },
    { Look::Ice,  980, 0.15, 24, 2.4, 3.6, 0.95, 16 },
    { Look::Ice, 1280, 0.15, 38, 3.8, 5.6, 1.00,  6 },
};
// Snow: many small far flakes, fewer and faster near ones, and now and then one so near that it is a soft blur.
constexpr Layer kSnow[] = {
    { Look::Flake, 28, 0.25, 0, 1.3,  2.4, 0.80, 130,  9 },
    { Look::Flake, 44, 0.25, 0, 2.4,  4.2, 0.86,  76, 15 },
    { Look::Flake, 68, 0.22, 0, 4.2,  7.6, 0.92,  24, 22 },
    { Look::Blur, 104, 0.18, 0, 9.0, 15.0, 0.24,   4, 30 },
};
// Snow grains: fine and dry, they fall straighter than flakes.
constexpr Layer kGrains[] = {
    { Look::Flake,  70, 0.2, 0, 0.8, 1.3, 0.65, 240, 3 },
    { Look::Flake, 100, 0.2, 0, 1.1, 1.8, 0.80, 130, 4 },
    { Look::Flake, 140, 0.2, 0, 1.6, 2.4, 0.90,  40, 5 },
};
// Paper: fewer, thicker, shorter dashes, each in one flat tone. (With so few, a repeat would show: large tiles.)
constexpr Layer kPaperRain[] = {
    { Look::Dash, 480, 0, 25, 2.89, 3.91, 0.34, 24, 0, 1900, 1433 },
    { Look::Dash, 620, 0, 27, 3.57, 4.83, 0.42, 20, 0, 2140, 1571 },
    { Look::Dash, 760, 0, 30, 4.25, 5.75, 0.50, 14, 0, 2380, 1707 },
};

// A picture in one colour, reaching from (x0, y0) to (x1, y1) round its anchor; at(x, y) gives its opacity
// there. Four samples a pixel.
template <class F> CloudPicture PaintPiece(double x0, double y0, double x1, double y1, COLORREF c, F&& at) {
    CloudPicture out;
    out.x = std::floor(x0) - 1; out.y = std::floor(y0) - 1;
    out.w = (int)(std::ceil(x1) + 1 - out.x); out.h = (int)(std::ceil(y1) + 1 - out.y);
    out.px.assign(size_t(out.w) * out.h, 0);
    for (int j = 1; j < out.h - 1; ++j)         // (a clear pixel all round: neighbours in an atlas never bleed in)
        for (int i = 1; i < out.w - 1; ++i) {
            double a = 0;
            for (int s = 0; s < 4; ++s) a += std::clamp(at(out.x + i + 0.25 + 0.5 * (s & 1), out.y + j + 0.25 + 0.5 * (s >> 1)), 0.0, 1.0) / 4;
            auto byte = [a](int v) { return (uint32_t)std::lround(a * v); };
            out.px[size_t(j) * out.w + i] = byte(255) << 24 | byte(GetRValue(c)) << 16 | byte(GetGValue(c)) << 8 | byte(GetBValue(c));
        }
    return out;
}

double Smoothstep(double a, double b, double v) {
    const double t = std::clamp((v - a) / (b - a), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

// A streak: its head at the anchor, its tail `len` px back along (dirX, dirY). It widens and brightens toward
// the head. Thinner than the canvas can show, it gets fainter instead of breaking up into dashes.
CloudPicture PaintStreak(double dirX, double dirY, double len, double width, COLORREF c, double alpha) {
    const double reach = 1.5 + width;
    auto at = [=](double x, double y) {
        const double s = -(x * dirX + y * dirY), d = x * dirY - y * dirX;   // back from the head; to its side
        const double u = 1 - s / len;                                       // 0 at the tail, 1 at the head
        if (u <= 0) return 0.0;
        const double w = width * (0.45 + 0.55 * std::min(u, 1.0)), sigma = std::max(0.42 * w, 0.4);
        const double end = 1 - Smoothstep(-0.3 * width, 0.7 * width + 0.4, -s);   // rounded off below the head
        return alpha * std::pow(std::min(u, 1.0), 1.4) * end * std::min(1.0, std::sqrt(0.42 * w / sigma)) * std::exp(-d * d / (2 * sigma * sigma));
    };
    const double tx = -dirX * len, ty = -dirY * len;
    return PaintPiece(std::min(tx, 0.0) - reach, std::min(ty, 0.0) - reach, std::max(tx, 0.0) + reach, std::max(ty, 0.0) + reach, c, at);
}

// Paper's dash: a bar with round ends, one flat tone.
CloudPicture PaintDash(double dirX, double dirY, double len, double width, COLORREF c, double alpha) {
    auto at = [=](double x, double y) {
        const double s = std::clamp(-(x * dirX + y * dirY), 0.0, len);
        return alpha * std::clamp(width / 2 + 0.25 - std::hypot(x + dirX * s, y + dirY * s) , 0.0, 0.5) * 2;
    };
    const double tx = -dirX * len, ty = -dirY * len, reach = width / 2 + 0.5;
    return PaintPiece(std::min(tx, 0.0) - reach, std::min(ty, 0.0) - reach, std::max(tx, 0.0) + reach, std::max(ty, 0.0) + reach, c, at);
}

// A flake: a few soft lumps grown together, no two alike. light: over a light wallpaper, where a flake is darker than
// what is behind it and a firm edge would make a speck of ash of it: it fades out all round, the more so when large.
CloudPicture PaintFlake(double r, COLORREF c, double alpha, bool light, Rng& rng) {
    struct Lump { double x, y, k; } lumps[5];
    const int n = r < 1.6 ? 1 : 5;              // too small for a shape
    const double turn = rng.Range(0, 2 * kPi), flat = rng.Range(0.65, 1.0);
    for (int i = 0; i < n; ++i) {
        const double a = i * 2 * kPi / 5 + rng.Range(-0.5, 0.5), d = n == 1 ? 0 : r * rng.Range(0.30, 0.74);
        const double x = d * std::cos(a), y = d * std::sin(a) * flat, size = n == 1 ? 0.7 * r : r * rng.Range(0.22, 0.40);
        lumps[i] = { x * std::cos(turn) - y * std::sin(turn), x * std::sin(turn) + y * std::cos(turn), (light && n > 1 ? 0.55 : 1) / (2 * size * size) };
    }
    auto shape = [&](double x, double y) {
        double m = 0;
        for (int i = 0; i < n; ++i) m += std::exp(-((x - lumps[i].x) * (x - lumps[i].x) + (y - lumps[i].y) * (y - lumps[i].y)) * lumps[i].k);
        return n == 1 ? m : light ? 1 - std::exp(-0.9 * m) : Smoothstep(0.08, 1.05, m);
    };
    if (light) alpha *= 1 - 0.2 * std::clamp((r - 1.5) / 5, 0.0, 1.0);
    const double reach = light ? 2.2 * r + 1 : 1.7 * r + 0.5;
    return PaintPiece(-reach, -reach, reach, reach, c, [&](double x, double y) { return alpha * shape(x, y); });
}

// A flake out of focus: an even, soft-edged disc.
CloudPicture PaintBlur(double r, COLORREF c, double alpha) {
    auto at = [&](double x, double y) { return alpha * (1 - Smoothstep(0.35 * r, r, std::hypot(x, y))); };
    return PaintPiece(-r, -r, r, r, c, at);
}

// A pellet or a hailstone: a small round stone, with a faint blur `len` px long behind it.
CloudPicture PaintIce(double dirX, double dirY, double len, double r, COLORREF c, double alpha) {
    auto stone = [=](double x, double y, double size, double soft) { return 1 - Smoothstep(size - soft, size + soft, std::hypot(x, y)); };
    auto at = [&](double x, double y) {
        const double s = std::clamp(-(x * dirX + y * dirY), 0.0, len), u = 1 - s / len;
        const double d = std::hypot(x + dirX * s, y + dirY * s), w = r * (0.35 + 0.65 * u);
        return alpha * std::max(stone(x, y, r, 0.3 * r + 0.35), 0.3 * u * u * (1 - Smoothstep(0.2 * w, w + 0.4, d)));
    };
    const double tx = -dirX * len, ty = -dirY * len, reach = 1.3 * r + 1;
    const double x0 = std::min(tx, 0.0) - reach, y0 = std::min(ty, 0.0) - reach, x1 = std::max(tx, 0.0) + reach, y1 = std::max(ty, 0.0) + reach;
    return PaintPiece(x0, y0, x1, y1, c, at);
}

}   // namespace

FallScene MakeFall(const Params& p, int w, int h, double q, bool light) {
    const bool paper = p.style == Style::Paper, snow = p.kind == Kind::Snow;
    const double k = p.dpi / 96.0, r = k * q;   // canvas px per DIP
    const double gain = p.opacity / 0.4 * (paper && light ? 1.2 : 1);
    const double crowd = std::min(k, 1.25) * std::min(k, 1.25);   // a scaled-up desktop is looked at from closer: a few more pieces
    COLORREF color = p.color;
    if (p.icy) color = Mix(color, light ? RGB(0x3C, 0x5F, 0x82) : RGB(0xC8, 0xE6, 0xFF), 0.45);
    else if (paper) color = Mix(color, light ? RGB(40, 70, 110) : RGB(120, 150, 215), 0.4);   // bluer than the clouds
    // Over a light wallpaper, where white would vanish, flakes are a pale blue-grey and ice is a darker one.
    const COLORREF flakes = light ? Mix(p.color, RGB(150, 179, 221), 0.6) : p.color;
    const COLORREF ice = light ? Mix(p.color, RGB(0x5A, 0x80, 0xA8), 0.5) : RGB(0xF4, 0xFA, 0xFF);

    std::vector<Layer> specs;
    auto add = [&](const auto& set, double lengthK = 1, double sizeK = 1, double speedK = 1) {
        for (Layer l : set) { l.length *= lengthK; l.sizeMin *= sizeK; l.sizeMax *= sizeK; l.speed *= speedK; specs.push_back(l); }
    };
    if (paper) p.icy ? add(kPaperRain, 0.45, 1.2, 0.62) : add(kPaperRain);
    else if (snow) p.fine ? add(kGrains) : add(kSnow);
    else if (p.icy) add(kSleet);
    else p.fine ? add(kDrizzle) : add(kRain);
    if (!paper && p.hail) add(kHail);

    FallScene scene;
    Rng rng(p.seed);
    for (const Layer& L : specs) {
        const bool drop = L.look == Look::Streak || L.look == Look::Dash, flake = L.look == Look::Flake || L.look == Look::Blur;
        // Rain leans along its velocity; a strong wind is capped so it never goes sideways. Ice is heavier, but falls
        // in the same air as the rain round it, and snow is light: slower layers lean more.
        const double still = p.windVx < 0 ? -kStillSlant : kStillSlant;
        const double ang = drop ? std::clamp(std::atan2((double)p.windVx, L.speed) + still, -kMaxSlant, kMaxSlant)
                                : std::atan(std::clamp(p.windVx * 0.5 / L.speed, flake ? -1.2 : -0.35, flake ? 1.2 : 0.35)) + (flake ? 0 : still);
        const double dirX = std::sin(ang), dirY = std::cos(ang), vy = L.speed * r;
        FallLayer out;
        const double room = 2 * (L.length * 1.4 + L.sizeMax * 3 + L.sway * 1.6) * r + 8;   // the widest picture stays whole as it wraps
        out.tileW = L.tileW ? std::max(16.0, std::round(L.tileW * r)) : w + room;
        out.tileH = L.tileH ? std::max(16.0, std::round(L.tileH * r)) : h + room;
        const size_t count = (size_t)std::lround(p.density * (out.tileW / r) * (out.tileH / r) / 1e6 * crowd * L.perMP), first = scene.pics.size();
        const double alpha = std::min(L.alpha * gain * (light && !drop ? 0.9 : 1), 1.0);
        for (size_t i = 0; i < count; ++i) {
            FallPiece o;
            o.x = rng.Range(0, out.tileW); o.y = rng.Range(0, out.tileH);
            if (paper || i < kPictures) {
                const double len = L.length * r * (flake ? 0 : rng.Range(0.6, 1.4)), size = rng.Range(L.sizeMin, L.sizeMax) * r;
                const double a = alpha * (paper ? 1 : flake ? rng.Range(0.6, 1.0) : rng.Range(0.45, 1.0));
                switch (L.look) {
                case Look::Streak: scene.pics.push_back(PaintStreak(dirX, dirY, len, size, color, a)); break;
                case Look::Dash: scene.pics.push_back(PaintDash(dirX, dirY, len, size, color, a)); break;
                case Look::Flake: scene.pics.push_back(PaintFlake(size, flakes, a, light, rng)); break;
                case Look::Blur: scene.pics.push_back(PaintBlur(size, flakes, a)); break;
                case Look::Ice: scene.pics.push_back(PaintIce(dirX, dirY, len, size, ice, a)); break;
                }
            }
            o.pic = paper ? scene.pics.size() - 1 : first + i % kPictures;
            const double own = L.spread > 0 ? rng.Range(1 - L.spread, 1 + L.spread) : 1;
            o.vy = vy * own;
            o.vx = o.vy * std::tan(ang);
            if (L.sway > 0) {
                const double amp = L.sway * r * rng.Range(0.5, 1.0), rate = 2 * kPi / rng.Range(5, 9);
                o.sway[0] = { amp, rate, rng.Range(0, 2 * kPi) };
                o.sway[1] = { amp * 0.45, rate * rng.Range(1.6, 2.4), rng.Range(0, 2 * kPi) };
            }
            out.pieces.push_back(o);
        }
        scene.layers.push_back(std::move(out));
    }
    return scene;
}

}   // namespace weatherfx
