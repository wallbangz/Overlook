#pragma once
#include <windows.h>
#include "wallpaper.h"

// Tints `base` toward the hue of the wallpaper behind the clock, like the macOS lock screen's
// vibrant text. Works in OKLab: keeps the base colour's lightness (moved only as far as needed
// for the colour to fit in sRGB), takes the wallpaper's hue, and scales chroma by `strength`
// (0..1) and by how colourful the wallpaper actually is, so grey wallpapers leave text neutral.
// E.g. white over a dark purple night sky at strength 0.35 -> #E2DFFE (lavender).
COLORREF TintColor(COLORREF base, const WallpaperSample& wall, double strength);

// How well translucent text reads. Greys here are sRGB values, 0..1, which is what the compositor blends.
double GreyOf(double lstar);       // the grey with that CIE L*
double GreyOf(COLORREF c);         // the grey as light as c
double ContrastRatio(double greyA, double greyB);   // WCAG's: 1 (the same) .. 21 (black on white)
// The least opacity (0..1) at which `text` over `back` keeps `ratio`; 1 if even solid text doesn't. dark: the text is
// meant to be darker than what is behind it.
double OpacityFor(double text, double back, double ratio, bool dark);
