#pragma once
#include <windows.h>
#include <deque>
#include <memory>
#include <string>
#include <vector>
#include <wrl/client.h>
#include <d2d1_1.h>
#include <dwrite_3.h>
#include <wincodec.h>
#include <dcomp.h>
#include "settings.h"

using Microsoft::WRL::ComPtr;

// AdaptiveLegibility: the most a busy wallpaper gets of shadow (opacity %, blur DIPs).
constexpr double kLegibleShadowOpacity = 90, kLegibleShadowBlur = 12;
// Below this contrast with the wallpaper the settings window says that the text is hard to read (WCAG asks 3 of large text,
// but the shadow helps too).
constexpr double kFaintRatio = 2.4;

// The shadow in two layers (ShadowInLayers): a tight one that draws the letters' edge, over a wide soft one. Thin strokes
// leave little of a wide blur, so small lines get narrower blurs and a stronger wide one than the big time.
struct ShadowLayer {
    double blur = 0;      // DIPs (gaussian std deviation)
    double opacity = 0;   // 0..1, the most it gets
    double gain = 1;      // how much the blurred text is strengthened, up to that
    double offsetY = 0;   // DIPs
    double Reach() const;   // how far from the text it shows, DIPs
};
struct ShadowPair { ShadowLayer wide, tight; };
// For text of `size` DIPs, with ShadowOpacity, ShadowBlur and ShadowOffsetY as set (they scale both layers), and `need`,
// 0..1, of AdaptiveLegibility's help.
ShadowPair ShadowOf(double size, double opacity, double blur, double offsetY, double need);

// Result of laying out one frame, in physical pixels of the target monitor.
struct ClockGeometry {
    int width = 0, height = 0;   // bitmap/window size
    int anchorX = 0;             // horizontal centre of the text, inside the bitmap; in a corner (Position) its outer edge
    int anchorY = 0;             // vertical centre of the date+time block (date cap top .. time baseline); in a corner the
                                 // digits' top, or at the bottom the last line's baseline
    int middleY = 0;             // the middle of all lines (date cap top .. the last line's baseline); in a corner as anchorY
    RECT ink{};                  // approximate text area inside the bitmap (for wallpaper sampling)
    RECT lines{};                // every line's box (date to now playing), inside the bitmap; in a bottom corner also the room kept for one that is missing
};

// Everything needed to draw one frame; kept alive so the previous minute can be re-drawn
// piecewise during a transition.
struct FrameLayout {
    ComPtr<IDWriteTextLayout> time, date, weather, media;   // all but time and date may be null (no line)
    D2D1_POINT_2F timeOrigin{}, dateOrigin{}, weatherOrigin{}, mediaOrigin{};   // DIPs inside the bitmap
    Place place;                 // where on the screen it is laid out for
    ClockGeometry g;
    float dpi = 96;
    std::wstring timeText;
    // Drawn icons in the weather line (sunrise/sunset): text position of their inline box.
    struct Icon { UINT32 pos; wchar_t kind; };   // kind: kSunriseIcon, kSunsetIcon or an icon:: placeholder
    std::vector<Icon> weatherIcons, mediaIcons;
    float mediaBaseline = 0;     // DIPs from the media layout's top to its baseline
    float mediaAlpha = 1;        // extra opacity of the now-playing line (dimmed while paused)
    float secondaryAlpha = 1;    // extra opacity of the weather and now-playing lines (SecondaryOpacity)
    float weatherBaseline = 0;   // DIPs from the weather layout's top to its baseline
    float weatherCap = 0, mediaCap = 0;   // cap heights of the weather and now-playing lines, DIPs
    float weatherWidth = 0;      // width of the weather line, DIPs (0 = none)
    float timeRefWidth = 0;      // width of the time with every digit as "0", DIPs: the now-playing line's width budget
    float hhmmWidth = 0;         // width of "00:00", DIPs, whatever the time
    float weatherBudget = 0;     // the most the weather line may take: WeatherMaxWidth % of that, and what the screen has room for
    // Style the frame was laid out with (each monitor can have its own settings).
    double opacity = 90, shadowOpacity = 0, shadowBlur = 0, shadowOffsetY = 0;
    bool shadow = false;
    bool shadowLayers = false;   // in two layers (ShadowInLayers); shadowOpacity and shadowBlur then stay as set, and legibility says how much more
    double timeSize = 0, lineSize = 0;   // DIPs: the time's, and the smallest of the other lines'
    double legibility = 0;       // AdaptiveLegibility's boost for this frame, 0..1
    bool guide = false;          // self-test: draw the centre line
    int colonIndex = -1;         // the time character that keeps its place, the colon (-1 = it has none: its ink is centred instead)
    float colonAt = 0;           // that place, DIPs from the centre line: 0, unless the hour has one digit or AM/PM follows
    ComPtr<IDWriteTextLayout> timeStill;   // in a corner: the time that decides the time's place, with every digit but the first as "0"
    std::wstring timeStillText;            // its text
    std::wstring dateText, weatherText, mediaText;   // what the lines say (CentreLines' cache key)
    std::wstring styleKey;       // fonts, sizes, widths and DPI the lines were laid out with (same)
};

// Placeholders in the weather text for icons the renderer draws (private use area).
constexpr wchar_t kSunriseIcon = 0xE000, kSunsetIcon = 0xE001;

// One row of a self-test gallery: a label line, then (optionally) a rendered frame bitmap.
struct GalleryRow {
    std::wstring label;
    ComPtr<ID2D1Bitmap1> bmp;   // null = label-only row
    float srcTop = 0;           // px of the bitmap to skip from its top (crops to the weather line)
};

class ClockRenderer {
public:
    bool Init();   // factories + embedded fonts

    // Step 1: build text layouts and compute the bitmap geometry.
    // weather: the line under the time ("" = none), in the date's font. kSunriseIcon /
    // kSunsetIcon and the icon:: placeholders (icons.h) are drawn by the renderer itself; any
    // other symbol (U+2600 and up) falls back to Segoe UI Symbol, monochrome.
    // media: the now-playing line under the weather ("" = none), cut with an ellipsis at
    // NowPlayingMaxWidth % of the time's width, and at room: the width there is on the screen, DIPs (0 = plenty).
    bool Prepare(const Settings& s, UINT dpi, const std::wstring& date, const std::wstring& time,
                 const std::wstring& weather, FrameLayout& f, const std::wstring& media = std::wstring(), float room = 0);
    // Self-test: the pixels of a frame, premultiplied BGRA, one row after the other.
    bool ReadFrame(ID2D1Bitmap1* bmp, std::vector<BYTE>& px);
    // Step 2: draw text + shadow into a finished, premultiplied frame bitmap.
    // timeMask: bit i set = time character i is drawn; the others keep their place but are invisible.
    // part: only these pixels of the frame, in a bitmap of that size.
    // weatherFrom, weatherTo: only these characters of the weather line; the others keep their place, as in the time.
    ComPtr<ID2D1Bitmap1> RenderFrame(const FrameLayout& f, COLORREF color, bool darkText,
                                     bool drawDate = true, UINT32 timeMask = ~0u, bool drawWeather = true,
                                     bool drawMedia = true, const RECT* part = nullptr,
                                     UINT32 weatherFrom = 0, UINT32 weatherTo = ~0u);
    // Pixels from the frame's left edge to the leading edge of time character `index`.
    float TimeCharX(const FrameLayout& f, UINT32 index);
    // Characters `from`..`to` - 1 of the time inside the frame, whole px: from their leading to their trailing edge, and
    // from the top of the digits to their baseline.
    bool TimeBox(const FrameLayout& f, UINT32 from, UINT32 to, RECT& box);
    // The same for one of the other lines. digits: its rows are those of the digits, else also what reaches over and under them.
    enum Line { kDateLine, kTimeLine, kWeatherLine, kMediaLine };
    bool LineBox(const FrameLayout& f, Line line, UINT32 from, UINT32 to, bool digits, RECT& box);
    // Pixels from the frame's left edge to the leading edge of the weather line's character `index`, or to its end.
    float WeatherCharX(const FrameLayout& f, UINT32 index);
    // That box with room around it for the ink that stands out and for the shadow, from a whole DIP on: what RenderFrame's `part` needs.
    RECT WithShadow(const FrameLayout& f, RECT box) const;

    // Step 3: show it through DirectComposition (per-pixel alpha).
    // The 24H2+ desktop (Progman) has no GDI redirection surface, so layered/GDI content
    // in its children is never composited; DirectComposition content is.
    // pos: px of the frame's top-left inside the window.
    bool ShowFrame(HWND hwnd, ID2D1Bitmap1* bmp, POINT pos);

    // The screensaver's backdrop, below everything else in the window: a surface of `size` px with the
    // wallpaper as the desktop shows it on the monitor `mon` (rect as the wallpaper reports it; virt:
    // all of them, where span and tile start; position: DESKTOP_WALLPAPER_POSITION; bg: the colour
    // around it; "" path = the colour alone), darkened by dim (0..1). The monitor's top-left sits at
    // `shift` and monitor px count k px each (the preview is small). The image is decoded once,
    // scaled to what it covers, drawn, and released: only the surface stays. False (nothing shown)
    // if the image can't be read.
    bool ShowBackdrop(HWND hwnd, const std::wstring& path, int position, COLORREF bg, const RECT& mon, const RECT& virt,
                      SIZE size, double k, POINT shift, double dim);
    // The same layer filled with one colour (a 1 x 1 surface stretched to size): the screensaver's
    // black, for windows with no redirection bitmap. ShowBackdrop later replaces it. Commits.
    bool ShowSolid(HWND hwnd, SIZE size, COLORREF color);

    // Transition run by the compositor (DWM): each layer becomes a visual whose offset and
    // opacity are DirectComposition animations, so it is sampled at the display's refresh rate
    // in sync with vblank (60 Hz, 240 Hz, ...) with no per-frame work in this process.
    // Positions are px inside the window. Motion and fades follow a smoothstep ease.
    struct AnimLayer {
        enum Kind { Solid, FadeIn, FadeOut, Roll } kind;
        ID2D1Bitmap1* bmp;
        float x0, y0, x1, y1;   // position at the start / end
        // Roll (roll.h): bmp comes in from below, to (x1, y1), and `old` leaves upwards from (oldX, oldY). The window
        // they are seen through moves like any other layer, by x0,y0 -> x1,y1.
        ID2D1Bitmap1* old = nullptr;
        float oldX = 0, oldY = 0;
        float top = 0, bottom = 0;     // the rows of the digits, or of the line, at the end, px in the window
        double begin = 0, length = 1;  // when, as parts of the transition
    };
    // textAlpha: the text's own opacity; the fade-out curve is shaped with it so that a pixel
    // covered by both fading layers blends linearly (no dip mid-fade, as plain stacking would give).
    bool Animate(HWND hwnd, const AnimLayer* layers, int count, double seconds, double textAlpha);
    void ReleaseTarget(HWND hwnd);   // before a target window goes away (nullptr = all)

    // Everything in the window as one, for the screensaver's start: Conceal makes it fully see-through while
    // it is drawn, Reveal fades it in over `seconds` (0: solid at once, and DWM's extra layer goes). They
    // show at the next Commit(), so several windows change in the same frame. False = nothing changed.
    bool Conceal(HWND hwnd);
    bool Reveal(HWND hwnd, double seconds);

    // Weather effects (weatherfx.cpp) draw into a container visual that sits below the text in
    // the same window, with the same devices. keep: objects the effect must hold while it runs
    // (cleared with the layer). Changes show at the next Commit().
    IDCompositionVisual* FxLayer(HWND hwnd, std::vector<ComPtr<IUnknown>>** keep);
    // Takes the effect layer out of the window's tree (DWM stops drawing and animating it) or puts
    // it back, fading it in over fadeSeconds; what it holds is kept. Commits when it changes.
    void SetFxShown(HWND hwnd, bool shown, double fadeSeconds);
    // A small pill with `text` (e.g. "DEBUG MODE") at x, its top at y (px in the window), above the
    // clock text; side: 0 = x is its left end, 0.5 = its middle, 1 = its right end. "" fades it out.
    // amber: a warning, else a plain light grey. Redrawn only when the text, colour or DPI changes. Commits.
    void ShowBadge(HWND hwnd, const std::wstring& text, bool amber, int x, int y, float side, float dpi);
    IDCompositionDevice* Dcomp() { return dcomp_.Get(); }
    ID2D1DeviceContext* OffDc() { return offDc_.Get(); }
    bool Commit();
    // A Commit failed and the composition device reports itself invalid. The owner then calls
    // ResetDevices, which drops the devices and every window's composition (bitmaps made on the
    // old device included: the owner must drop those too), so the next draw starts afresh.
    bool DeviceLost() const { return lost_; }
    void ResetDevices();

    // Self-test: stacks the rows (label, then the frame cropped from srcTop to its bottom) on an
    // opaque dark background and writes a PNG. dpi: the DPI the row bitmaps were rendered at.
    bool SaveGallery(const std::wstring& path, const std::vector<GalleryRow>& rows, float dpi);
    // Preview: a monitor of size `mon` (px) showing its wallpaper as the desktop does (position:
    // DESKTOP_WALLPAPER_POSITION; bg: the colour around it), with frames drawn on top at px
    // positions; written as a PNG scaled by `scale`.
    struct ScenePart { ID2D1Bitmap1* bmp; D2D1_POINT_2F pos; float opacity = 1; float top = 0, bottom = 0; };   // pos: monitor px; top < bottom: only those rows of the monitor
    struct SceneWall { std::wstring path; float opacity = 1; };                       // drawn in order
    bool SaveScene(const std::wstring& path, SIZE mon, const std::vector<SceneWall>& walls, int position, COLORREF bg,
                   const std::vector<ScenePart>& parts, float scale);
    // The settings window's live preview: a monitor as the desktop (or the screensaver) shows it,
    // scaled to `px`: the wallpaper (all position modes, `dim` darkens it; no image = the colour alone,
    // `gradient` = a neutral made-up backdrop for --settings-shot) with the frames drawn on top (parts: bitmap
    // from RenderFrame, pos in monitor px). Read back as premultiplied BGRA, `pitch` bytes a row. The
    // decoded wallpaper is kept (keyed by path, file time, mode and size) until ReleasePreview.
    struct PreviewScene {
        std::wstring path;                     // "" = no image
        int position = 4;                      // DESKTOP_WALLPAPER_POSITION
        COLORREF bg = 0;
        RECT mon{}, virt{};                    // as the wallpaper reports them (WallpaperInfo)
        double dim = 0;                        // 0..1
        bool gradient = false;
    };
    bool RenderPreview(const PreviewScene& scene, SIZE px, const std::vector<ScenePart>& parts,
                       std::vector<BYTE>& pbgra, UINT& pitch);
    void ReleasePreview() { previewCache_ = PreviewCache(); }
    // The average colour and lightness of an image filling a monitor of size mon, over rc (px).
    bool SampleImage(const std::wstring& path, SIZE mon, const RECT& rc, struct WallpaperSample& out);

    // Where a text layout's ink lies, in DIPs from the layout's left edge (drawn at 4 px per DIP
    // on the CPU): the ink box's edges.
    struct Ink { float left = 0, right = 0; };
    bool MeasureInk(IDWriteTextLayout* layout, Ink& ink);

    // How far one line's ink box, as drawn in the frame (icons included, at the frame's DPI),
    // sits from the centre line, in DIPs (+ = right). Edges are estimated to a fraction of a
    // pixel from the coverage of the outermost columns.
    // timeMask (kTimeLine): which time characters count, e.g. only the colon. box (optional): the ink's box, px
    // in the bitmap; widthDip (optional): its width.
    bool LineInkOffset(const FrameLayout& f, Line line, float& offsetDip, UINT32 timeMask = ~0u, RECT* box = nullptr,
                       float* widthDip = nullptr);
    // Step 1b, after Prepare: moves the date, weather and now-playing lines so their ink, not
    // their advance box, is centred (a leading icon or a trailing "°" otherwise pulls a line
    // aside). The time is trued up too, by its colon. In a corner the lines' ink ends at the outer edge instead.
    void CentreLines(FrameLayout& f);

    // Notification-area icon: the app icon's clock and hill, white or black,
    // `size` px square with its lines on every `grid`th pixel (see SharedIconSize).
    HICON MakeTrayIcon(int size, int grid, bool lightTaskbar);

private:
    ComPtr<IDWriteTextLayout> MakeLayout(const std::wstring& text, const std::wstring& family, DWRITE_FONT_WEIGHT w,
                                         float size, float trackingPct, const std::wstring& features);

    // The time's layout, in the font's equal-width digits.
    ComPtr<IDWriteTextLayout> MakeTimeLayout(const std::wstring& text, const Settings& s);
    ComPtr<IDWriteTextLayout> MakeWeatherLayout(const std::wstring& text, const Settings& s, double size,
                                                std::vector<FrameLayout::Icon>& icons);
    // A time's ink (MeasureInk), kept for the last few times.
    bool TimeInk(IDWriteTextLayout* layout, const std::wstring& text, const Settings& s, Ink& ink);
    // Prepare's second half for a corner.
    void PlaceInCorner(const Settings& s, double mediaSize, FrameLayout& f);
    // LineInkOffset, once per text and style. originX: the line's.
    bool LineInk(const FrameLayout& f, Line line, float originX, UINT32 timeMask, float& offsetDip, float& widthDip);
    void DrawSunIcon(ID2D1SolidColorBrush* brush, float x, float baseline, float capH, bool sunrise, float dpi);
    void DrawWeatherIcon(ID2D1SolidColorBrush* brush, float x, float baseline, float capH, wchar_t kind);
    std::vector<std::pair<wchar_t, ComPtr<ID2D1Geometry>>> iconGeo_;   // built once per icon, in icon units
    ComPtr<ID2D1StrokeStyle> roundCaps_;
    bool CreateDevices();
    void DrawShadowLayer(ID2D1Bitmap1* text, const ShadowLayer& layer, bool darkText);
    void CommitFailed(HRESULT hr);   // logs; sets lost_ when the device is invalid
    bool lost_ = false;
    struct BackdropImage { ComPtr<ID2D1Bitmap1> bmp; double L = 0, T = 0, R = 0, B = 0; bool tile = false; };   // ShowBackdrop
    bool LoadBackdrop(const std::wstring& path, int position, const RECT& mon, const RECT& virt, double k, POINT shift,
                      BackdropImage& out);
    void PaintBackdrop(ID2D1DeviceContext* dc, const BackdropImage& img, COLORREF bg, SIZE size, double dim, bool gradient = false);
    struct PreviewCache { std::wstring key; BackdropImage img; };   // RenderPreview: the wallpaper as drawn last time
    PreviewCache previewCache_;
    struct Image { std::wstring path; UINT w = 0, h = 0; std::vector<BYTE> px; };   // decoded, PBGRA
    std::deque<Image> images_;   // --preview / --demo backgrounds (a deque: DecodeImage's pointers stay valid)
    const Image* DecodeImage(const std::wstring& path);
    bool SavePng(ID2D1Bitmap1* target, UINT W, UINT H, float dpi, const std::wstring& path);   // opaque image
    // One composition target per clock window (one window per monitor).
    struct Target {
        HWND hwnd = nullptr;
        ComPtr<IDCompositionTarget> target;
        ComPtr<IDCompositionVisual> root;       // holds fx (bottom) and visual (top)
        ComPtr<IDCompositionEffectGroup> rootGroup;   // Conceal / Reveal: the opacity of all of it, else unused
        ComPtr<IUnknown> rootFade;
        ComPtr<IDCompositionVisual> fx;         // weather effects
        std::vector<ComPtr<IUnknown>> fxKeep;
        bool fxShown = true;                    // fx is in the tree (SetFxShown)
        ComPtr<IUnknown> fxRevealGroup, fxRevealFade;   // the fade-in of the last SetFxShown(true)
        ComPtr<IDCompositionVisual> visual;     // the text: static frame or transition layers
        ComPtr<IDCompositionVisual> backdrop;   // below the effects: the screensaver's wallpaper (ShowBackdrop), else unused
        ComPtr<IDCompositionSurface> backdropSurface;
        ComPtr<IDCompositionVisual> badge;      // above the text (DEBUG MODE), empty when unused
        ComPtr<IDCompositionSurface> badgeSurface;
        ComPtr<IDCompositionEffectGroup> badgeGroup;   // its opacity, for the fade-out
        std::wstring badgeKey;
        int badgeW = 0, badgeH = 0;
        ComPtr<IDCompositionSurface> surface;   // the static frame
        int surfaceW = 0, surfaceH = 0;
        std::vector<ComPtr<IUnknown>> anim;     // visuals/surfaces/effects of a running transition
    };
    Target* EnsureTarget(HWND hwnd);
    bool CopyToSurface(IDCompositionSurface* surface, ID2D1Bitmap1* bmp);
    ComPtr<IDCompositionAnimation> Ease(double seconds, float from, float to);
    ComPtr<IDCompositionAnimation> EaseAt(double begin, double seconds, float from, float to);   // Ease, after a wait
    ComPtr<IDCompositionAnimation> RollMove(double begin, double seconds, float from, float to);   // roll::Move, after a wait
    bool AddRoll(Target& t, const AnimLayer& L, IDCompositionVisual* below, double seconds, ComPtr<IDCompositionVisual>& out);
    ComPtr<IDCompositionSurface> LayerSurface(ID2D1Bitmap1* bmp);   // a new surface with a copy of bmp
    ComPtr<IDCompositionAnimation> FadeOutCurve(double seconds, double textAlpha);

    ComPtr<ID2D1Factory1> d2d_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<ID2D1DeviceContext> offDc_;          // draws the text layer
    ComPtr<IDCompositionDevice> dcomp_;
    std::vector<std::unique_ptr<Target>> targets_;   // (each stays where it is: FxLayer hands out pointers into them)
    ComPtr<IDWriteFactory5> dw_;
    ComPtr<IWICImagingFactory> wic_;
    ComPtr<IDWriteInMemoryFontFileLoader> loader_;
    ComPtr<IDWriteFontCollection1> fonts_;
    std::wstring timeFamily_, dateFamily_;
    std::vector<std::pair<std::wstring, Ink>> inkCache_;   // the time's ink, by text + style (a few entries)
    // CentreLines: each line's ink centre relative to its (whole-pixel) origin, and its width, DIPs, by line + text +
    // style, so a frame that is redrawn unchanged doesn't render and read back its lines again.
    struct LineSpan { std::wstring key; float middle = 0, width = 0; };
    std::vector<LineSpan> lineCache_;
    DWRITE_FONT_METRICS timeMetrics_{}, dateMetrics_{};
};
