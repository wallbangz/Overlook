#include "clouds.h"
#include <algorithm>
#include <cmath>

namespace weatherfx {
namespace {

float SmoothStep(float a, float b, float v) {
    const float t = std::clamp((v - a) / (b - a), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

}   // namespace

// Like real cumulus: each cloud is a wide body with puffs heaped on it and a flattish base, with sky
// between the clouds; the ones higher up (overhead) are bigger.
std::vector<Cloud> LayOutClouds(double W, double H, double P, double density, Rng& rng) {
    // A heavier sky hangs lower: bases down to 27 % of the height when light, 40 % when overcast.
    const double baseMax = 0.21 + 0.12 * std::clamp(density, 0.5, 1.6);
    // Over 1.5 screens: at density 1 about 6 in view with small gaps; 0.5 = a few scattered
    // clouds, 1.6 = nearly overcast.
    const int n = std::clamp((int)std::lround(9 * density), 4, 16);
    // Above normal amounts, an overcast sky also closes up overhead: a ceiling of big clouds
    // along the top edge, behind the others (7 extra at 1.6).
    const int nTop = density > 1 ? (int)std::lround((density - 1) * 12) : 0;
    std::vector<Cloud> clouds;
    for (int i = 0; i < n + nTop; ++i) {
        Cloud c{};
        c.ceiling = i >= n;
        if (c.ceiling) {
            const int t = i - n;
            c.cx = (t + rng.Range(0.1, 0.9)) / nTop * P;
            c.r0 = W * rng.Range(0.08, 0.11);
            c.base = c.r0 * 0.85 + rng.Range(0.0, 0.06) * H;   // the body just inside the top edge
        } else {
            c.cx = (i + 0.5 + rng.Range(-0.3, 0.3)) / n * P;    // stratified over one period, sky between
            c.base = rng.Range(0.12, baseMax) * H;               // where its flattish base sits
            // Perspective: a cloud higher up (overhead) is bigger than one further down.
            const double overhead = 1 - (c.base / H - 0.12) / (baseMax - 0.12);   // 1 at the top of the range, 0 at the bottom
            c.r0 = W * rng.Range(0.06, 0.09) * (0.75 + 0.6 * overhead);
        }
        // Puffs side by side along the base, tallest a little off the middle and small at the ends,
        // then a few heaped on top. Each overlaps its neighbours by more than half.
        const double half = c.r0 * rng.Range(1.25, 1.7), peak = rng.Range(-0.35, 0.35);
        const int m = 6 + (int)(rng.Unit() * 3);
        for (int j = 0; j < m; ++j) {
            const double u = std::clamp((j + 0.5 + rng.Range(-0.3, 0.3)) / m * 2 - 1, -1.0, 1.0);   // along the base, -1..1
            const double tall = 1 - std::pow(std::abs(u - peak) / (1 + std::abs(peak)), 1.6);
            const double r = c.r0 * (0.5 + 0.43 * tall) * rng.Range(0.85, 1.15);
            c.puffs.push_back({ u * half, c.base - r * rng.Range(0.55, 0.75), r });
            if (tall > 0.45 && rng.Unit() < 0.75) {
                const double r2 = r * rng.Range(0.5, 0.75);
                c.puffs.push_back({ u * half + rng.Range(-0.4, 0.4) * r, c.base - r * rng.Range(1.15, 1.5), r2 });
            }
        }
        c.noiseU = rng.Range(0, 256); c.noiseV = rng.Range(0, 256);
        // Its extent, with room for the noise to push the outline about.
        c.x0 = c.y0 = 1e9; c.x1 = c.y1 = -1e9;
        const double room = 0.6 * c.r0;
        for (const CloudPuff& f : c.puffs) {
            c.x0 = std::min(c.x0, f.x - f.r - room); c.x1 = std::max(c.x1, f.x + f.r + room);
            c.y0 = std::min(c.y0, f.y - f.r - room); c.y1 = std::max(c.y1, f.y + f.r + room);
        }
        c.y1 = std::min(c.y1, c.base + 0.8 * c.r0);
        clouds.push_back(std::move(c));
    }
    // The ceiling at the back, then the big (near) clouds in front.
    std::stable_sort(clouds.begin(), clouds.end(), [](const Cloud& a, const Cloud& b) {
        return a.ceiling != b.ceiling ? a.ceiling : a.r0 < b.r0;
    });
    return clouds;
}

// Five octaves of gradient noise, each on a lattice that wraps at the edges.
CloudPainter::CloudPainter() : noise_(size_t(kSide) * kSide, 0.f) {
    Rng rng(0xC10Du);   // (always the same noise: the clouds differ by where they read it)
    float amp = 0.95f;
    for (int cells = 4; cells <= 64; cells *= 2, amp *= 0.5f) {
        std::vector<float> gx(size_t(cells) * cells), gy(gx.size());
        for (size_t i = 0; i < gx.size(); ++i) {
            const double a = rng.Range(0, 6.283185307179586);
            gx[i] = (float)std::cos(a); gy[i] = (float)std::sin(a);
        }
        const float step = float(cells) / kSide;
        for (int y = 0; y < kSide; ++y)
            for (int x = 0; x < kSide; ++x) {
                const float fx = x * step, fy = y * step;
                const int ix = (int)fx, iy = (int)fy, jx = (ix + 1) % cells, jy = (iy + 1) % cells;
                const float dx = fx - ix, dy = fy - iy;
                auto dot = [&](int cx, int cy, float ox, float oy) {
                    const size_t g = size_t(cy) * cells + cx;
                    return gx[g] * ox + gy[g] * oy;
                };
                const float sx = dx * dx * dx * (dx * (dx * 6 - 15) + 10), sy = dy * dy * dy * (dy * (dy * 6 - 15) + 10);
                const float top = std::lerp(dot(ix, iy, dx, dy), dot(jx, iy, dx - 1, dy), sx);
                const float bottom = std::lerp(dot(ix, jy, dx, dy - 1), dot(jx, jy, dx - 1, dy - 1), sx);
                noise_[size_t(y) * kSide + x] += amp * std::lerp(top, bottom, sy);
            }
    }
}

float CloudPainter::Noise(float u, float v) const {   // u, v >= 0
    const int iu = int(u), iv = int(v);
    const float du = u - iu, dv = v - iv;
    const int x = iu & (kSide - 1), y = iv & (kSide - 1), x1 = (x + 1) & (kSide - 1), y1 = (y + 1) & (kSide - 1);
    const float* a = noise_.data() + size_t(y) * kSide, *b = noise_.data() + size_t(y1) * kSide;
    const float top = a[x] + (a[x1] - a[x]) * du, bottom = b[x] + (b[x1] - b[x]) * du;
    return top + (bottom - top) * dv;
}

// The puffs' masses add up to one smooth field, so no puff has an edge of its own inside the cloud.
// Noise bends that field and frays its outline; the light comes from above and fades with the
// amount of cloud it has passed through, which leaves bright tops and a grey base.
CloudPicture CloudPainter::Paint(const Cloud& c, double q, COLORREF lit, COLORREF shade, double alpha) const {
    const int w = std::max(4, (int)std::ceil((c.x1 - c.x0) * q)), h = std::max(4, (int)std::ceil((c.y1 - c.y0) * q));
    std::vector<uint32_t> px(size_t(w) * h, 0);
    int left = w, right = -1, first = h, last = -1;   // the columns and rows with some cloud in them
    const int topRow = (int)std::floor((-0.06 * c.base - c.y0) * q);   // above the screen, also when the cloud has shrunk toward its base
    // From here on lengths are in units of r0, x from the picture's left edge and y from the base.
    const float step = float(1 / (q * c.r0)), top = float((c.y0 - c.base) / c.r0) + step / 2;
    const float kTexels = 42, kBend = 0.55f;   // noise texels per r0; how far the noise bends the shape
    struct Puff { float x, y, r, k; };
    std::vector<Puff> puffs, row;
    for (const CloudPuff& f : c.puffs) {
        const float r = float(f.r / c.r0);
        puffs.push_back({ float((f.x - c.x0) / c.r0) - step / 2, float((f.y - c.base) / c.r0), r, 1 / (r * r) });
    }
    std::vector<float> depth(w, 0.f), next(w, 0.f);   // the cloud above this row
    for (int j = 0; j < h; ++j) {
        const float y = top + j * step, v = float(c.noiseV) + j * step * kTexels;
        row.clear();
        for (const Puff& f : puffs) if (std::abs(y - f.y) < f.r + kBend) row.push_back(f);
        for (int i = 0; i < w; ++i) {
            // Light from above, spread a little sideways on its way down.
            const float above = 0.4f * depth[i] + 0.3f * (depth[std::max(i - 2, 0)] + depth[std::min(i + 2, w - 1)]);
            next[i] = above;
            const float x = i * step, u = float(c.noiseU) + x * kTexels;
            const float sx = x + (Noise(u, v) + 0.35f * Noise(u * 3.1f + 40, v * 3.1f + 83)) * kBend,
                        sy = y + (Noise(u + 97.3f, v + 151.7f) + 0.35f * Noise(u * 3.1f + 171, v * 3.1f + 22)) * kBend;
            float mass = 0;
            for (const Puff& f : row) {
                const float dx = sx - f.x, dy = sy - f.y, d = 1 - (dx * dx + dy * dy) * f.k;
                if (d > 0) mass += d * d;
            }
            if (mass <= 0) continue;
            mass = (1 - std::exp(-1.15f * mass)) * (1 - SmoothStep(-0.55f, 0.30f, sy));   // solid inside; the flattish base
            const float fray = Noise(u * 2.3f + 31, v * 2.3f + 57);
            float dens = SmoothStep(0.04f, 0.92f, mass + 0.42f * fray * (1.15f - mass)) * (0.92f + 0.25f * fray);
            dens *= SmoothStep(0.f, 0.07f, mass);   // no specks adrift around the cloud
            // Nothing reaches the picture's edge, whatever the noise did.
            dens = std::clamp(dens * SmoothStep(0, 0.10f, std::min({ i, w - 1 - i, j, h - 1 - j }) * step), 0.f, 1.f);
            if (dens <= 0) continue;
            next[i] = above + dens * step;
            const float relief = Noise(u * 1.4f + 11, v * 1.4f + 7) - Noise(u * 1.4f + 11, v * 1.4f + 1);   // small folds
            const float light = std::clamp(std::exp(-1.5f * above) + 0.22f * relief, 0.f, 1.f), a = float(alpha) * dens;
            auto mix = [&](int from, int to) { return uint32_t(a * (from + (to - from) * light) + 0.5f); };
            px[size_t(j) * w + i] = uint32_t(a * 255 + 0.5f) << 24 | mix(GetRValue(shade), GetRValue(lit)) << 16 |
                                    mix(GetGValue(shade), GetGValue(lit)) << 8 | mix(GetBValue(shade), GetBValue(lit));
            if (a * 255 >= 2.5f && j >= topRow) {   // (less can't be seen)
                left = std::min(left, i); right = std::max(right, i);
                first = std::min(first, j); last = j;
            }
        }
        std::swap(depth, next);
    }
    CloudPicture pic;
    if (right < 0) return pic;
    // Cropped, so the compositor doesn't blend the clear surroundings or what is above the screen.
    pic.w = right - left + 3; pic.h = last - first + 3;
    pic.x = c.x0 + (left - 1) / q; pic.y = c.y0 + (first - 1) / q;
    pic.px.assign(size_t(pic.w) * pic.h, 0);
    for (int j = first; j <= last; ++j)
        std::copy_n(&px[size_t(j) * w + left], right - left + 1, &pic.px[size_t(j - first + 1) * pic.w + 1]);
    return pic;
}

CloudPicture CloudPainter::PaintFog(int w, int h, double aspect, COLORREF color, double alpha, double u0, double v0) const {
    CloudPicture pic;
    pic.w = w; pic.h = h;
    pic.px.resize(size_t(w) * h);
    Rng rng(0xF06u);
    // Once round the noise across the width, and whole multiples of that for the finer detail, so
    // both ends meet. Fog lies in layers: everything is about three times wider than tall.
    const float du = float(kSide) / w, dv = float(kSide / aspect * 3) / h;
    for (int j = 0; j < h; ++j) {
        const float y = (j + 0.5f) / h, v = float(v0) + j * dv;   // y: 0 at the top, 1 at the bottom
        for (int i = 0; i < w; ++i) {
            const float u = float(u0) + i * du;
            const float bend = Noise(u + 60, v + 130) * 12;       // texels: curls the wisps
            const float swell = Noise(u, v * 0.35f + 20), wisp = Noise(u + bend + 90, v * 0.8f + bend * 0.5f);
            const float depth = y + 0.42f * swell + 0.16f * wisp;   // how far below the fog's upper edge
            float dens = SmoothStep(0.18f, 1.05f, depth) * std::clamp(0.84f + 0.42f * wisp, 0.f, 1.f);
            dens *= SmoothStep(0, 0.22f, y);                      // clear at the picture's top, whatever the noise did
            // Dithered: a slope this gentle would show 8-bit steps on a dark wallpaper.
            const float a = std::clamp(float(alpha) * dens * 255 + float(rng.Unit()) - 0.5f, 0.f, 255.f);
            const uint32_t A = uint32_t(a + 0.5f);
            auto part = [&](int c) { return (A * c + 127) / 255; };
            pic.px[size_t(j) * w + i] = A << 24 | part(GetRValue(color)) << 16 | part(GetGValue(color)) << 8 | part(GetBValue(color));
        }
    }
    return pic;
}
}   // namespace weatherfx