#pragma once
// The transition's Roll style (TransitionStyle=roll): what changes, a digit of the time or (part of) another line, moves
// up and out of a window as high as itself, and the new one comes in from below. The window's top and bottom edges are soft. The
// compositor has no soft clip, so each edge is a few bands one above the other, and what passes a band is drawn at the
// band's own opacity. ClockRenderer::Animate and --demo both take the shape and the motion from here.
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace roll {

constexpr double kPitch = 1.32;     // how far a character moves, in digit heights: the two never overlap
constexpr double kFeather = 0.085;  // each soft edge, in digit heights
constexpr int    kEdgeBands = 6;    // at most, in each edge
constexpr double kOpen = 0.28;      // at rest nothing is cut, not even the shadow: the edges close over this part of the
                                    // motion for the character that leaves, and open again over the last such part for the new one
constexpr double kStagger = 0.08;   // of the transition, from the start of one character to the next one's

// Rows [top, bottom) of the window, px, and how much is seen there while the characters move.
struct Band { float top, bottom, seen; };

// top, bottom: the digits' rows at rest, whole px. The first and last band reach as far as anything is drawn.
inline std::vector<Band> Bands(float top, float bottom) {
    constexpr float kFar = 16384.f;
    const float h = bottom - top, pad = std::max(1.f, std::round(h * 0.015f));   // round digits stand out a little
    const int feather = std::max(1, (int)std::lround(h * kFeather)), n = std::min(feather, kEdgeBands);
    std::vector<Band> b;
    const float t = top - pad - feather, e = bottom + pad;
    b.push_back({ t - kFar, t, 0.f });
    auto at = [&](int i) { return (float)(feather * i / n); };   // (whole px, or neighbours would show a seam)
    for (int i = 0; i < n; ++i) b.push_back({ t + at(i), t + at(i + 1), (i + 0.5f) / n });
    b.push_back({ top - pad, e, 1.f });
    for (int i = 0; i < n; ++i) b.push_back({ e + at(i), e + at(i + 1), 1 - (i + 0.5f) / n });
    b.push_back({ e + feather, e + feather + kFar, 0.f });
    return b;
}
inline float Pitch(float top, float bottom) { return std::round((bottom - top) * (float)kPitch); }

inline double Smooth(double u) { u = std::clamp(u, 0.0, 1.0); return u * u * (3 - 2 * u); }
// Slow, fast, slow: more so than Smooth.
inline double Move(double u) { u = std::clamp(u, 0.0, 1.0); return u < 0.5 ? 4 * u * u * u : 1 - 4 * (1 - u) * (1 - u) * (1 - u); }
// The opacity of the character that leaves and of the new one in a band, at u (0..1) of their motion.
inline double SeenLeaving(double seen, double u) { return 1 + (seen - 1) * Smooth(u / kOpen); }
inline double SeenComing(double seen, double u) { return seen + (1 - seen) * Smooth((u - (1 - kOpen)) / kOpen); }

// When the k-th of n changing characters moves, as parts of the transition: from .first on, for .second.
inline std::pair<double, double> Turn(int k, int n) {
    const double step = std::min(kStagger, n > 1 ? 0.4 / (n - 1) : 0.0);
    return { step * k, 1 - step * (n - 1) };
}

// What differs between two texts: characters [from, oldTo) of the old one became [from, newTo) of the new one. What
// stands before and after them is the same in both. One of the two can be empty. Where more than one word changed, no
// word is cut: "13°  L 3°" to "25°  L 4°" is all of it, not all but the last "°", which would wander about by itself.
struct Change { size_t from, oldTo, newTo; };
inline Change Changed(const std::wstring& was, const std::wstring& now) {
    const size_t least = std::min(was.size(), now.size());
    size_t head = 0, tail = 0;
    while (head < least && was[head] == now[head]) ++head;
    while (tail < least - head && was[was.size() - 1 - tail] == now[now.size() - 1 - tail]) ++tail;
    auto half = [](wchar_t c, wchar_t first) { return c >= first && c < first + 0x400; };   // of a surrogate pair: never cut one
    if (head && half(was[head - 1], (wchar_t)0xD800)) --head;
    if (tail && half(was[was.size() - tail], (wchar_t)0xDC00)) --tail;
    auto inWord = [](const std::wstring& t, size_t i) { return i > 0 && i < t.size() && t[i - 1] != L' ' && t[i] != L' '; };
    auto spaced = [&](const std::wstring& t) { return t.find(L' ', head) < t.size() - tail; };
    if (spaced(was) || spaced(now)) {
        while (inWord(was, head) || inWord(now, head)) --head;
        while (inWord(was, was.size() - tail) || inWord(now, now.size() - tail)) --tail;
    }
    return { head, was.size() - tail, now.size() - tail };
}

}  // namespace roll
