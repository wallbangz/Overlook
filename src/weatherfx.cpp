#include "weatherfx.h"
#include "clouds.h"
#include "fall.h"
#include "render.h"
#include "sky.h"
#include "fall_vs.h"   // from fall.hlsl (build.cmd)
#include "fall_ps.h"
#include <d2d1_1helper.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <algorithm>
#include <functional>
#include <memory>
#include <new>
#include <thread>
#include <vector>

// Everything here runs once per Show(): shapes are drawn into a few composition surfaces, then
// bound to looping DirectComposition animations. DWM evaluates the curves each frame; this
// process never wakes for the effect. What falls is the exception (FallEngine below): rain, snow and hail are
// drawn by this process at 60 Hz into one swap chain, which costs DWM far less than three
// full-screen tile layers animated at the display's refresh rate.
namespace weatherfx {
namespace {

std::atomic<bool> g_fxLost{ false };   // a falling effect's device failed: TakeDeviceLost

using Keep = std::vector<ComPtr<IUnknown>>;
constexpr double kPi = 3.14159265358979323846;

// One cubic piece of a periodic curve: v(t) = c0 + c1 u + c2 u^2 + c3 u^3, u = t - t0.
struct Seg { double t0, dur, c[4]; };

// Smoothstep from a to b over h seconds (zero slope at both ends, so pieces join smoothly).
Seg Smooth(double t0, double h, double a, double b) {
    const double d = b - a;
    return { t0, h, { a, 0, 3 * d / (h * h), -2 * d / (h * h * h) } };
}

// Binds a curve of period P to an animation, started `phase` seconds into it, repeating
// forever. The period is walked twice and clipped to [phase, phase + P), so a piece cut by the
// phase is re-expressed around its new start (polynomial shift: p(u + s)).
ComPtr<IDCompositionAnimation> Loop(IDCompositionDevice* dc, const std::vector<Seg>& segs, double P, double phase) {
    ComPtr<IDCompositionAnimation> a;
    if (!dc || FAILED(dc->CreateAnimation(&a))) return nullptr;
    phase = std::fmod(std::max(phase, 0.0), P);
    const size_t n = segs.size();
    for (size_t k = 0; k < 2 * n; ++k) {
        const Seg& g = segs[k % n];
        const double t0 = g.t0 + (k >= n ? P : 0), lo = std::max(t0, phase), hi = std::min(t0 + g.dur, phase + P);
        if (hi - lo < 1e-6) continue;
        const double s = lo - t0, *c = g.c;
        const double a0 = c[0] + s * (c[1] + s * (c[2] + s * c[3]));
        const double a1 = c[1] + s * (2 * c[2] + 3 * c[3] * s);
        const double a2 = c[2] + 3 * c[3] * s;
        if (FAILED(a->AddCubic(lo - phase, (float)a0, (float)a1, (float)a2, (float)c[3]))) return nullptr;
    }
    // AddRepeat(begin, d): from `begin` on, replay the d seconds before it, forever.
    if (FAILED(a->AddRepeat(P, P))) return nullptr;
    return a;
}

// a -> b at constant speed over T, then jump back: seamless when a and b are one tile apart.
ComPtr<IDCompositionAnimation> LinearLoop(IDCompositionDevice* dc, double a, double b, double T) {
    return Loop(dc, { { 0, T, { a, (b - a) / T, 0, 0 } } }, T, 0);
}

// lo -> hi -> lo with smoothstep halves: close enough to a sine for slow breathing.
ComPtr<IDCompositionAnimation> Breathe(IDCompositionDevice* dc, double lo, double hi, double P, double phase) {
    return Loop(dc, { Smooth(0, P / 2, lo, hi), Smooth(P / 2, P / 2, hi, lo) }, P, phase);
}

// One-shot, from one value to another, then still (same curve as ClockRenderer::Ease, which is private).
ComPtr<IDCompositionAnimation> Ease(IDCompositionDevice* dc, double T, float from, float to) {
    ComPtr<IDCompositionAnimation> a;
    if (!dc || FAILED(dc->CreateAnimation(&a))) return nullptr;
    const double d = to - from;
    a->AddCubic(0.0, from, 0.f, (float)(3 * d / (T * T)), (float)(-2 * d / (T * T * T)));
    a->End(T, to);
    return a;
}

D2D1_COLOR_F Color(COLORREF c, float alpha) {
    return D2D1::ColorF(GetRValue(c) / 255.f, GetGValue(c) / 255.f, GetBValue(c) / 255.f, alpha);
}

// Opens a surface for drawing in pixels, its origin at (0,0) and clipped to its own w x h (a
// composition surface may live in a shared atlas; the clip keeps strokes off the neighbours).
bool Begin(IDCompositionSurface* s, int w, int h, ComPtr<ID2D1DeviceContext>& dc) {
    POINT off{};
    HRESULT hr = s->BeginDraw(nullptr, IID_PPV_ARGS(&dc), &off);
    if (FAILED(hr)) { Log(L"weatherfx: surface BeginDraw failed 0x%08X", hr); return false; }
    dc->SetDpi(96, 96);
    dc->SetTransform(D2D1::Matrix3x2F::Translation((float)off.x, (float)off.y));
    dc->PushAxisAlignedClip(D2D1::RectF(0, 0, (float)w, (float)h), D2D1_ANTIALIAS_MODE_ALIASED);
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    return true;
}

bool End(IDCompositionSurface* s, ID2D1DeviceContext* dc) {
    dc->PopAxisAlignedClip();
    HRESULT hr = s->EndDraw();
    if (FAILED(hr)) { Log(L"weatherfx: surface EndDraw failed 0x%08X", hr); return false; }
    return true;
}

ComPtr<IDCompositionSurface> NewSurface(IDCompositionDevice* dc, int w, int h) {
    ComPtr<IDCompositionSurface> s;
    HRESULT hr = dc->CreateSurface(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &s);
    if (FAILED(hr)) { Log(L"weatherfx: CreateSurface %dx%d failed 0x%08X", w, h, hr); return nullptr; }
    return s;
}

// A surface holding a painted picture.
ComPtr<IDCompositionSurface> PictureSurface(IDCompositionDevice* dcomp, const CloudPicture& pic) {
    auto surface = NewSurface(dcomp, pic.w, pic.h);
    ComPtr<ID2D1DeviceContext> dc;
    if (!surface || !Begin(surface.Get(), pic.w, pic.h, dc)) return nullptr;
    ComPtr<ID2D1Bitmap> bmp;
    const HRESULT hr = dc->CreateBitmap(D2D1::SizeU(pic.w, pic.h), pic.px.data(), pic.w * 4, D2D1::BitmapProperties(
                                        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &bmp);
    if (SUCCEEDED(hr)) dc->DrawBitmap(bmp.Get(), nullptr, 1.f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    else Log(L"weatherfx: picture %dx%d failed 0x%08X", pic.w, pic.h, hr);
    if (!End(surface.Get(), dc.Get()) || FAILED(hr)) return nullptr;
    return surface;
}

// A visual showing `surface`, sx and sy times its size, with its top-left at (x, y) in `parent`; it goes above
// `below` (null: it is the parent's first). hard: for pictures side by side, or the seam would show as a fine line.
bool AddStretched(IDCompositionDevice* dcomp, IDCompositionVisual* parent, Keep& keep, IDCompositionSurface* surface,
                  double x, double y, double sx, double sy, bool hard, IDCompositionVisual* below, IDCompositionVisual** out = nullptr) {
    ComPtr<IDCompositionVisual> v;
    ComPtr<IDCompositionScaleTransform> st;
    if (FAILED(dcomp->CreateVisual(&v)) || FAILED(dcomp->CreateScaleTransform(&st))) return false;
    st->SetCenterX(0.f); st->SetCenterY(0.f);
    st->SetScaleX((float)sx); st->SetScaleY((float)sy);
    v->SetContent(surface);
    v->SetTransform(st.Get());
    v->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
    if (hard) v->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD);
    v->SetOffsetX((float)x);
    v->SetOffsetY((float)y);
    if (FAILED(parent->AddVisual(v.Get(), TRUE, below))) return false;
    keep.push_back(v); keep.push_back(st);
    if (out) *out = v.Get();   // (alive as long as `keep`)
    return true;
}

// The same for a picture that holds q px per screen px.
bool AddPicture(IDCompositionDevice* dcomp, IDCompositionVisual* parent, Keep& keep, IDCompositionSurface* surface,
                double x, double y, double q, IDCompositionVisual* below, IDCompositionVisual** out = nullptr) {
    return AddStretched(dcomp, parent, keep, surface, x, y, 1 / q, 1 / q, false, below, out);
}

// Something to do when a layer is emptied, as a COM object to fit in Keep.
class AtRelease final : public IUnknown {
public:
    explicit AtRelease(std::function<void()> f) : f_(std::move(f)) {}
    ~AtRelease() { f_(); }
    AtRelease(const AtRelease&) = delete;
    AtRelease& operator=(const AtRelease&) = delete;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == __uuidof(IUnknown)) { *out = static_cast<IUnknown*>(this); AddRef(); return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG n = --refs_;
        if (!n) delete this;
        return n;
    }

private:
    std::atomic<ULONG> refs_{ 1 };
    std::function<void()> f_;
};

void Reset(IDCompositionVisual* layer, Keep* keep) {
    layer->RemoveAllVisuals();
    layer->SetEffect(nullptr);
    keep->clear();
}

double Luminance(COLORREF c) {   // rough, gamma-encoded: only to tell light shapes from dark ones
    return (0.2126 * GetRValue(c) + 0.7152 * GetGValue(c) + 0.0722 * GetBValue(c)) / 255;
}
bool OnLight(const Params& p) { return Luminance(p.color) < 0.6; }   // mid-grey shapes are for a light wallpaper

// ---- Clouds: soft cumulus drifting with the wind across the top of the screen. ----
// clouds.cpp lays them out and paints each as one picture, its noise and shading included. The whole
// set drifts sideways, periodic in X so the loop never shows a seam, and each cloud slowly swells
// and settles. No per-cloud effect groups: DWM only moves and scales a few bitmaps.
constexpr double kCloudR0 = 192;                 // a cloud's body size in its picture, px (at most 1:1)

double CloudPeriod(const Params& p) { return p.width * 1.5; }   // px: wider than the screen plus the widest cloud
double PaperPeriod(const Params& p) { return std::round(CloudPeriod(p)); }   // whole, so a sheet of fog meets itself exactly
double CloudScale(const Cloud& c) { return std::min(1.0, kCloudR0 / std::max(c.r0, 1.0)); }   // picture px per screen px

// A sky's pictures: the Smooth style's clouds, laid out and painted, or the sprites of sky.h for the rest.
struct SkyScene {
    std::vector<Cloud> clouds;
    std::vector<CloudPicture> pics;   // one per cloud
    std::vector<SkySprite> sprites;   // the sun, and everything Paper
    Rng rng{ 0 };                     // as the layout left it, for the clouds' motion
    double ms = 0;                    // what the painting took
};

// Calls paint(i) for i in [0, n) on up to eight threads. background: they give way to everything else.
// Throws bad_alloc if any of them ran out of memory (an exception that left a helper would end the clock).
template <class F> void PaintAll(size_t n, bool background, F&& paint) {
    std::atomic<size_t> next{ 0 };
    std::atomic<bool> failed{ false };
    auto work = [&] {
        if (background) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        try {
            for (size_t i; !failed && (i = next++) < n;) paint(i);
        } catch (const std::exception&) { failed = true; }
    };
    {
        std::vector<std::jthread> helpers;
        try {
            for (unsigned i = std::clamp(std::thread::hardware_concurrency(), 1u, 8u); i > 1; --i) helpers.emplace_back(work);
        } catch (const std::exception&) {}   // no more threads: those there are do it all
        work();
    }   // (the helpers are joined here)
    if (failed) throw std::bad_alloc();
}

void PaintSmoothClouds(const Params& p, bool background, SkyScene* scene) {
    scene->clouds = LayOutClouds(p.width, p.height, CloudPeriod(p), p.density, scene->rng);

    // Bright tops and grey undersides. Mid-grey shapes (a bright wallpaper) have paler tops instead
    // of darker undersides, so they stay grey overall.
    auto toward = [&](int r, int g, int b, double t) {
        auto m = [t](int from, int to) { return (BYTE)std::lround(from + (to - from) * t); };
        return RGB(m(GetRValue(p.color), r), m(GetGValue(p.color), g), m(GetBValue(p.color), b));
    };
    const bool grey = Luminance(p.color) < 0.6;
    const COLORREF lit = grey ? toward(0xE8, 0xF0, 0xFC, 0.5) : p.color, shade = toward(0, 0, 0, grey ? 0.1 : 0.58);
    const double alpha = std::min(p.opacity * (0.85 + 0.15 * p.density), 0.9);   // a heavier sky is a little more solid

    const std::vector<Cloud>& clouds = scene->clouds;
    std::vector<CloudPicture>& pics = scene->pics;
    pics.resize(clouds.size());
    const CloudPainter painter;
    PaintAll(clouds.size(), background, [&](size_t i) { pics[i] = painter.Paint(clouds[i], CloudScale(clouds[i]), lit, shade, alpha); });
}

void PaintPaperSky(const Params& p, bool background, SkyScene* scene) {   // clouds or fog
    const bool fog = p.kind == Kind::Fog, light = OnLight(p);
    const double P = PaperPeriod(p), gain = p.opacity / 0.4;
    PaperFog mist;
    if (fog) mist = LayOutPaperFog(p.width, p.height, P, light ? p.density : p.density * 0.5, scene->rng);   // lower on a dark wallpaper, see BuildFog
    const std::vector<PaperShape> shapes = fog ? std::move(mist.wisps) : LayOutPaperClouds(p.width, p.height, P, p.density, scene->rng);
    const double unit = SkyUnit(p.width, p.height);
    scene->sprites.resize(shapes.size() + mist.sheets.size());
    PaintAll(scene->sprites.size(), background, [&](size_t i) {
        if (i >= shapes.size()) {
            const PaperSheet& s = mist.sheets[i - shapes.size()];
            scene->sprites[i] = PaintPaperSheet(s, p.height, P, unit, FogTone(p.color, light, s.row, gain));
            return;
        }
        const int row = shapes[i].row;
        scene->sprites[i] = PaintPaper(shapes, i, P, unit,
                                       fog ? FogTone(p.color, light, row, gain) : CloudTone(p.color, light, p.kind == Kind::Rain, row, gain));
    });
}

void PaintClearSky(const Params& p, SkyScene* scene) {
    const bool light = OnLight(p);
    const double gain = p.opacity / 0.4;
    if (!p.isDay && p.style == Style::Paper) {
        // Moonlight is a little warm. On a light wallpaper, where a grey moon looks like a hole, it is a pale gold, and the small stars stay grey.
        const PaperMoonTones tone = light
            ? PaperMoonTones{ RGB(249, 234, 197), RGB(194, 172, 123), Mix(p.color, RGB(255, 255, 255), 0.35), p.color, RGB(255, 250, 232), 0.62, 2.6, 0.12 }
            : PaperMoonTones{ Mix(p.color, RGB(255, 243, 218), 0.75), Mix(p.color, RGB(56, 52, 50), 0.34), Mix(p.color, RGB(16, 24, 44), 0.8),
                              Mix(p.color, RGB(255, 240, 205), 0.4), RGB(176, 196, 240), 0.34, 1, 0 };
        scene->sprites = PaintPaperMoon(p.width, p.height, tone, std::min((light ? 0.89 : 0.96) * gain, 0.95), p.moon, p.south, p.seed);
    } else if (!p.isDay) {
        scene->sprites = PaintSoftMoon(p.width, p.height, light, gain, p.moon, p.south, p.seed);
    } else if (p.style == Style::Paper) {
        scene->sprites = PaintPaperSun(p.width, p.height, light, gain);
    } else {
        scene->sprites = PaintSoftSun(p.width, p.height, light, gain);
    }
    // (only moved, not mirrored: the light still comes from the same side)
    if (p.left) for (SkySprite& s : scene->sprites) s.cx = p.width - s.cx;
}

const std::shared_ptr<const SkyScene> g_emptySky = std::make_shared<SkyScene>();   // made at the start: there may be no memory later

std::shared_ptr<const SkyScene> PaintSkyNow(const Params& p, bool background) {
    auto scene = std::make_shared<SkyScene>();
    scene->rng = Rng(p.seed);
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    if (p.kind == Kind::Sun) {
        if (background) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        PaintClearSky(p, scene.get());
    } else if (p.style == Style::Paper) {
        PaintPaperSky(p, background, scene.get());
    } else {
        PaintSmoothClouds(p, background, scene.get());
    }
    QueryPerformanceCounter(&t1);
    scene->ms = 1000.0 * (t1.QuadPart - t0.QuadPart) / f.QuadPart;
    return scene;
}

// Slow, and touches nothing shared: runs on any thread. background: gives way to everything else.
// Without the memory for it the sky is empty, until the effect changes: that must not end the clock.
std::shared_ptr<const SkyScene> PaintSky(const Params& p, bool background) {
    try {
        return PaintSkyNow(p, background);
    } catch (const std::exception&) {
        Log(L"weatherfx: sky: out of memory");
        return g_emptySky;
    }
}

// ---- The painting thread (PaintInBackground): it runs while there is a sky to paint, then ends. ----
struct Painting {
    Params p;                                  // of the sky (SkyFor)
    std::shared_ptr<const SkyScene> scene;     // null until painted
    bool wanted = true;                        // a window was told to wait for it since the last DropUnused
};
SRWLOCK g_paintLock = SRWLOCK_INIT;            // guards the two below
std::vector<Painting> g_paintings;
bool g_painterRuns = false;
HWND g_paintNotify = nullptr;                  // set once, before the first painting
UINT g_paintMsg = 0;

bool SameSky(const Params& a, const Params& b) {   // everything PaintSky looks at
    return a.kind == b.kind && a.style == b.style && a.isDay == b.isDay && a.width == b.width && a.height == b.height &&
           a.density == b.density && a.opacity == b.opacity && a.color == b.color && a.moon == b.moon && a.south == b.south && a.left == b.left && a.seed == b.seed;
}

Painting* FindPainting(const Params& p) {      // under g_paintLock
    for (Painting& g : g_paintings) if (SameSky(g.p, p)) return &g;
    return nullptr;
}

DWORD WINAPI PainterMain(void*) {
    for (;;) {
        Params p;
        AcquireSRWLockExclusive(&g_paintLock);
        const auto next = std::find_if(g_paintings.begin(), g_paintings.end(), [](const Painting& g) { return !g.scene; });
        const bool any = next != g_paintings.end();
        if (any) p = next->p;
        else g_painterRuns = false;
        ReleaseSRWLockExclusive(&g_paintLock);
        if (!any) return 0;

        auto scene = PaintSky(p, true);
        AcquireSRWLockExclusive(&g_paintLock);
        Painting* g = FindPainting(p);         // (gone if nobody wants it any more)
        if (g) g->scene = std::move(scene);
        ReleaseSRWLockExclusive(&g_paintLock);
        if (g) PostMessageW(g_paintNotify, g_paintMsg, 0, 0);
    }
}

// The sky painted for p, or painted now.
std::shared_ptr<const SkyScene> SkyReady(const Params& p) {
    std::shared_ptr<const SkyScene> scene;
    AcquireSRWLockShared(&g_paintLock);
    if (const Painting* g = FindPainting(p)) scene = g->scene;
    ReleaseSRWLockShared(&g_paintLock);
    return scene ? scene : PaintSky(p, false);
}

bool BuildClouds(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes) {
    const double k = p.dpi / 96.0;
    const auto scene = SkyReady(p);
    const std::vector<Cloud>& clouds = scene->clouds;
    Rng rng = scene->rng;

    // Drift: the clouds repeat every P px in X, and the drift container slides one period and
    // starts over (an identical picture).
    const double P = CloudPeriod(p);
    const double driftDip = std::clamp(std::abs(p.windVx) * 0.12, 6.0, 40.0);   // DIPs/s
    const double sign = p.windVx < 0 ? -1 : 1, T = P / (driftDip * k);
    ComPtr<IDCompositionVisual> drift;
    if (FAILED(dcomp->CreateVisual(&drift))) return false;
    auto driftX = LinearLoop(dcomp, sign > 0 ? -P : 0, sign > 0 ? 0 : -P, T);
    if (!driftX) return false;
    drift->SetOffsetX(driftX.Get());
    if (FAILED(layer->AddVisual(drift.Get(), TRUE, nullptr))) return false;
    keep.push_back(drift); keep.push_back(driftX);

    int visuals = 0, copies = 0;
    size_t cloudBytes = 0;
    IDCompositionVisual* belowCloud = nullptr;
    for (size_t i = 0; i < clouds.size(); ++i) {
        const Cloud& c = clouds[i];
        const double swell = rng.Range(0.025, 0.045), period = rng.Range(22, 38), phase = rng.Range(0, period);
        const CloudPicture& pic = scene->pics[i];
        if (!pic.w) continue;
        const double q = CloudScale(c);
        auto surface = PictureSurface(dcomp, pic);
        if (!surface) return false;
        keep.push_back(surface);
        cloudBytes += size_t(pic.w) * pic.h * 4;

        // Each cloud at x - P, x and x + P, so every position of the drift is covered. The drift
        // offset runs over [-P, 0], so the x - P copy is on screen only for a cloud near the end
        // of the period (its right edge, swollen, past P); the others never need it.
        for (int copy = -1; copy <= 1; ++copy) {
            if (copy < 0 && c.cx + (pic.x + pic.w / q) * (1 + swell) + 2 < P) continue;
            const double cx = c.cx + copy * P;
            ComPtr<IDCompositionVisual> cv;
            ComPtr<IDCompositionScaleTransform> st;
            if (FAILED(dcomp->CreateVisual(&cv)) || FAILED(dcomp->CreateScaleTransform(&st))) return false;
            // The cloud slowly swells and settles about its base, as cumulus build and fade (one
            // curve drives both axes).
            auto breathe = Breathe(dcomp, 1 - swell, 1 + swell, period, phase);
            if (!breathe) return false;
            st->SetCenterX((float)cx); st->SetCenterY((float)c.base);
            st->SetScaleX(breathe.Get()); st->SetScaleY(breathe.Get());
            cv->SetTransform(st.Get());
            if (FAILED(drift->AddVisual(cv.Get(), TRUE, belowCloud))) return false;
            belowCloud = cv.Get();
            keep.push_back(cv); keep.push_back(st); keep.push_back(breathe);

            // The picture, enlarged back to screen size.
            if (!AddPicture(dcomp, cv.Get(), keep, surface.Get(), cx + pic.x, pic.y, q, nullptr)) return false;
            visuals += 2;
            ++copies;
        }
    }
    bytes += cloudBytes;
    Log(L"weatherfx: clouds: %zu clouds, %d copies, %d visuals, %.1f MB painted in %.0f ms, drift %.0f DIP/s over %.0f s",
        clouds.size(), copies, visuals, cloudBytes / 1048576.0, scene->ms, sign * driftDip, T);
    return true;
}

// ---- The Paper style's clouds, and its fog low on the screen. ----
// Rows of flat shapes at different speeds, the far one slowest. A shape is one picture that only moves:
// no swelling, and nothing else to animate than one offset per row. Of a sheet of fog only the rolling edge
// is a picture; the rest of it is one flat colour that stands still.
bool BuildPaper(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes) {
    const auto scene = SkyReady(p);
    const bool fog = p.kind == Kind::Fog;
    const double k = p.dpi / 96.0, P = PaperPeriod(p), sign = p.windVx < 0 ? -1 : 1;
    const double nearDip = fog ? std::clamp(std::abs(p.windVx) * 0.1, 4.0, 25.0) : std::clamp(std::abs(p.windVx) * 0.12, 6.0, 40.0);   // DIPs/s
    const int rows = fog ? kPaperFogRows : kPaperCloudRows;
    int pictures = 0;
    size_t paperBytes = 0;
    IDCompositionVisual* belowRow = nullptr;
    for (int row = 0; row < rows; ++row) {
        const double speed = nearDip * k * std::lerp(fog ? 0.5 : 0.6, 1.0, double(row) / (rows - 1));
        ComPtr<IDCompositionVisual> drift;
        if (FAILED(dcomp->CreateVisual(&drift))) return false;
        auto x = LinearLoop(dcomp, sign > 0 ? -P : 0, sign > 0 ? 0 : -P, P / speed);
        if (!x) return false;
        drift->SetOffsetX(x.Get());
        if (FAILED(layer->AddVisual(drift.Get(), TRUE, belowRow))) return false;
        belowRow = drift.Get();
        keep.push_back(drift); keep.push_back(x);
        IDCompositionVisual* below = nullptr;
        for (const SkySprite& s : scene->sprites) {
            if (s.row != row) continue;
            auto surface = PictureSurface(dcomp, s.pic);
            if (!surface) return false;
            keep.push_back(surface);
            paperBytes += s.pic.px.size() * 4;
            if (s.below > 0) {
                // Two side by side cover the screen at every offset in [-P, 0].
                for (int copy = 0; copy < 2; ++copy, ++pictures)
                    if (!AddStretched(dcomp, drift.Get(), keep, surface.Get(), copy * P, s.pic.y, 1, 1, true, below, &below)) return false;
                CloudPicture flat{ 8, 8 };
                flat.px.assign(8 * 8, s.pic.px.back());
                auto rest = PictureSurface(dcomp, flat);
                if (!rest || !AddStretched(dcomp, layer, keep, rest.Get(), 0, s.pic.y + s.pic.h, p.width / 8.0, s.below / 8, true, belowRow, &belowRow))
                    return false;
                belowRow->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);   // (no softer towards its edges)
                keep.push_back(rest);
                continue;
            }
            // At x - P, x and x + P, as the smooth clouds; only the copies the drift, over [-P, 0], can bring on screen.
            for (int copy = -1; copy <= 1; ++copy) {
                const double left = s.cx + s.pic.x + copy * P, right = left + s.pic.w / s.q;
                if (right < 0 || left - P > p.width) continue;
                if (!AddPicture(dcomp, drift.Get(), keep, surface.Get(), left, s.cy + s.pic.y, s.q, below, &below)) return false;
                ++pictures;
            }
        }
    }
    bytes += paperBytes;
    Log(L"weatherfx: paper %s: %zu shapes, %d copies in %d rows, %.1f MB painted in %.0f ms, drift %.0f DIP/s", fog ? L"fog" : L"clouds",
        scene->sprites.size(), pictures, rows, paperBytes / 1048576.0, scene->ms, sign * nearDip);
    return true;
}

// ---- Sun: a clear sky (at night, a moon and stars). ----
// It stands still, so DWM has nothing to redraw on a clear day. Once a minute, with the clock, its rays
// turn a little further (Turn) and rest again.
constexpr double kTurnSeconds = 3;

struct Turning {
    int id;
    HWND hwnd;
    ComPtr<IDCompositionRotateTransform> rotate;
    double step, angle;   // degrees: at each minute, and so far
    bool cog;             // looks the same after a step: starts from 0 each time
};
std::vector<Turning> g_turning;   // UI thread only; an entry goes with its layer (AtRelease)

bool BuildSun(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes, HWND hwnd) {
    const auto scene = SkyReady(p);
    size_t sunBytes = 0;
    IDCompositionVisual* below = nullptr;
    for (const SkySprite& s : scene->sprites) {
        auto surface = PictureSurface(dcomp, s.pic);
        if (!surface) return false;
        keep.push_back(surface);
        sunBytes += s.pic.px.size() * 4;
        if (s.turn == 0) {
            if (!AddPicture(dcomp, layer, keep, surface.Get(), s.cx + s.pic.x, s.cy + s.pic.y, s.q, below, &below)) return false;
            continue;
        }
        ComPtr<IDCompositionVisual> wheel;
        ComPtr<IDCompositionRotateTransform> rotate;
        if (FAILED(dcomp->CreateVisual(&wheel)) || FAILED(dcomp->CreateRotateTransform(&rotate))) return false;
        rotate->SetCenterX((float)s.cx); rotate->SetCenterY((float)s.cy);
        rotate->SetAngle(0.f);
        wheel->SetTransform(rotate.Get());
        if (FAILED(layer->AddVisual(wheel.Get(), TRUE, below)) ||
            !AddPicture(dcomp, wheel.Get(), keep, surface.Get(), s.cx + s.pic.x, s.cy + s.pic.y, s.q, nullptr)) return false;
        below = wheel.Get();
        static int lastId = 0;
        const int id = ++lastId;
        g_turning.push_back({ id, hwnd, rotate, s.turn * 180 / kPi, 0, s.cog });
        ComPtr<IUnknown> hold;
        hold.Attach(new AtRelease([id] { std::erase_if(g_turning, [id](const Turning& t) { return t.id == id; }); }));
        keep.push_back(wheel); keep.push_back(hold);
    }
    bytes += sunBytes;
    Log(L"weatherfx: clear sky: %zu pictures, %.1f MB painted in %.0f ms", scene->sprites.size(), sunBytes / 1048576.0, scene->ms);
    return true;
}

// ---- What falls: rain, snow, hail. Laid out and painted by fall.cpp, drawn by FallEngine under a cover of clouds. ----
// Rain clouds are the cloud colour pushed toward storm: darker on a bright wallpaper (where the
// shapes are already mid-grey), greyer on a dark one (where they are light).
COLORREF StormColor(COLORREF c) {
    const double f = Luminance(c) < 0.6 ? 0.62 : 0.80;
    return RGB((BYTE)(GetRValue(c) * f), (BYTE)(GetGValue(c) * f), (BYTE)(GetBValue(c) * f));
}

// The pieces are drawn by this process, not animated by DWM: three full-screen layers of tiles
// scrolled by DirectComposition cost the compositor a full-screen blend per layer at every refresh
// (240 times a second on a fast display), enough to keep the GPU's memory clock up. Instead one
// small thread draws all depth layers into one swap chain at half resolution, 60 times a second,
// and the compositor only enlarges it. The pictures of the pieces are in one atlas, and the pieces'
// speeds and sway in one buffer; a frame is one draw call, in which the GPU works out from the time where
// each piece is (fall.hlsl), so it costs the CPU the same however many there are. They are small
// rectangles, so the software device never touches the empty pixels between them. Positions follow the
// clock, not a frame count, so the fall keeps its speed when a frame is late.
constexpr double kFallScale = 0.5;   // swap chain px per screen px; the compositor enlarges it (linear)
constexpr double kFallHz = 60;
constexpr DWORD kFallStopMs = 100;     // the most the UI thread waits for the drawing thread to end
constexpr int kAtlasW = 1024;          // (the widest picture is far narrower; the atlas would grow with it)
constexpr double kPlaceSeconds = 60;   // how often the pieces' places are written afresh

std::vector<class FallEngine*> g_fallEngines;   // UI thread only: SetPaused finds them by window

// Everything slow happens on the engine's thread, the D3D device (about 0.1 s) and the pictures included: the
// clock's thread shares its input with the desktop and only makes the empty composition surface that the
// swap chain is bound to. What falls appears with the first frame, early in the scene's fade-in.
// The thread keeps the engine alive for as long as it runs: a call into a hung graphics driver may not
// return for many seconds, and whatever it then touches must still be there.
class FallEngine final : public std::enable_shared_from_this<FallEngine> {
public:
    // light: over a light wallpaper. The canvas is w x h px, kFallScale of them per screen px.
    FallEngine(HWND hwnd, const Params& p, bool light, int w, int h) : hwnd_(hwnd), p_(p), light_(light), bw_(w), bh_(h) {}
    ~FallEngine() {
        if (thread_) CloseHandle(thread_);   // (this may be running on that thread, as it ends)
        if (timer_) CloseHandle(timer_);
        if (wake_) CloseHandle(wake_);
        if (surface_) CloseHandle(surface_);
    }
    FallEngine(const FallEngine&) = delete;
    FallEngine& operator=(const FallEngine&) = delete;

    // Starts the thread (UI thread). *content: what a visual shows it with.
    bool Start(IDCompositionDevice* dcomp, IUnknown** content) {
        QueryPerformanceFrequency(&freq_);
        QueryPerformanceCounter(&t0_);
        HRESULT hr = DCompositionCreateSurfaceHandle(COMPOSITIONOBJECT_ALL_ACCESS, nullptr, &surface_);
        if (SUCCEEDED(hr)) hr = dcomp->CreateSurfaceFromHandle(surface_, content);
        if (FAILED(hr)) { Log(L"weatherfx: falling: composition surface failed 0x%08X", hr); return false; }
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer_) timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);   // (before Windows 10 1803)
        if (!wake_ || !timer_) { Log(L"weatherfx: falling: no timer (%lu)", GetLastError()); return false; }
        auto self = std::make_unique<std::shared_ptr<FallEngine>>(shared_from_this());   // the thread's own reference
        thread_ = CreateThread(nullptr, 0, [](void* p) -> DWORD {
            const std::unique_ptr<std::shared_ptr<FallEngine>> own(static_cast<std::shared_ptr<FallEngine>*>(p));
            (*own)->Main();
            return 0;
        }, self.get(), 0, nullptr);
        if (!thread_) { Log(L"weatherfx: falling: no thread (%lu)", GetLastError()); return false; }
        (void)self.release();   // the thread's now
        g_fallEngines.push_back(this);
        return true;
    }
    // Ends the drawing (UI thread). The thread is normally done within a frame. This thread shares input with
    // the desktop, so it doesn't wait for one still setting up or stuck in the driver: that one frees the engine when it returns.
    void Stop() {
        std::erase(g_fallEngines, this);
        if (!thread_) return;
        stop_ = true;
        SetEvent(wake_);
        if (running_ && WaitForSingleObject(thread_, kFallStopMs) != WAIT_OBJECT_0) Log(L"weatherfx: drawing thread still busy; leaving it to finish");
    }
    HWND Hwnd() const { return hwnd_; }
    void SetPaused(bool paused) {
        if (paused_.exchange(paused) != paused) SetEvent(wake_);
    }

private:
    // Its own D3D device: the thread never shares a context with the clock's renderer. Only the swap chain goes to DComp.
    bool Init() {
        // The GPU when there is one: 60 frames a second in software cost far more CPU than the
        // drawing itself (WARP clears and presents every pixel). WARP if not.
        constexpr D3D_FEATURE_LEVEL kLevels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
        // A frame is one small draw call: handing it to a worker thread of the driver's costs far more CPU than it saves
        // (measured on NVIDIA: 7 to 9% of one core with that thread, 1 to 2% without). WARP keeps its threads: they do the drawing.
        constexpr UINT kFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, kFlags, kLevels, 3,
                                       D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
        hw_ = SUCCEEDED(hr);
        if (!hw_) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, kLevels, 3,
                                         D3D11_SDK_VERSION, &d3d_, nullptr, nullptr);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (SUCCEEDED(hr)) hr = d3d_.As(&dxgi);
        if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
        if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr)) {
            DXGI_SWAP_CHAIN_DESC1 d{};
            d.Width = bw_; d.Height = bh_;
            d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            d.BufferCount = 2;
            d.Scaling = DXGI_SCALING_STRETCH;
            d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
            ComPtr<IDXGIFactoryMedia> media;
            hr = factory.As(&media);
            if (SUCCEEDED(hr)) hr = media->CreateSwapChainForCompositionSurfaceHandle(d3d_.Get(), surface_, &d, nullptr, &swap_);
        }
        ComPtr<ID3D11Texture2D> back;
        if (SUCCEEDED(hr)) hr = swap_->GetBuffer(0, IID_PPV_ARGS(&back));   // (D3D11 flip model: always the back buffer)
        if (SUCCEEDED(hr)) hr = d3d_->CreateRenderTargetView(back.Get(), nullptr, &target_);
        if (SUCCEEDED(hr)) hr = SetPipeline();
        if (FAILED(hr)) {
            Log(L"weatherfx: falling: setup failed 0x%08X", hr);
            NoteLost(hr);
            return false;
        }
        return true;
    }
    // Everything but the pictures and the pieces. It stays set: nobody else draws with this device.
    HRESULT SetPipeline() {
        d3d_->GetImmediateContext(&dc_);
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        HRESULT hr = d3d_->CreateVertexShader(kFallVs, sizeof(kFallVs), nullptr, &vs);
        if (SUCCEEDED(hr)) hr = d3d_->CreatePixelShader(kFallPs, sizeof(kFallPs), nullptr, &ps);
        D3D11_INPUT_ELEMENT_DESC in[5];
        static constexpr const char* kNames[] = { "MOVE", "TILE", "SIZE", "FROM", "SWAY" };
        for (UINT i = 0; i < 5; ++i) in[i] = { kNames[i], 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, i * 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 };
        ComPtr<ID3D11InputLayout> layout;
        if (SUCCEEDED(hr)) hr = d3d_->CreateInputLayout(in, 5, kFallVs, sizeof(kFallVs), &layout);
        const CD3D11_BUFFER_DESC cb(sizeof(Frame), D3D11_BIND_CONSTANT_BUFFER);
        if (SUCCEEDED(hr)) hr = d3d_->CreateBuffer(&cb, nullptr, &frame_);
        CD3D11_BLEND_DESC bd{ CD3D11_DEFAULT() };   // over what is there, premultiplied
        bd.RenderTarget[0] = { TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD,
                               D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL };
        ComPtr<ID3D11BlendState> blend;
        if (SUCCEEDED(hr)) hr = d3d_->CreateBlendState(&bd, &blend);
        CD3D11_SAMPLER_DESC sd{ CD3D11_DEFAULT() };   // (linear, clamped)
        ComPtr<ID3D11SamplerState> sampler;
        if (SUCCEEDED(hr)) hr = d3d_->CreateSamplerState(&sd, &sampler);
        if (FAILED(hr)) return hr;
        const D3D11_VIEWPORT view{ 0, 0, (float)bw_, (float)bh_, 0, 1 };
        dc_->IASetInputLayout(layout.Get());
        dc_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        dc_->VSSetShader(vs.Get(), nullptr, 0);
        dc_->VSSetConstantBuffers(0, 1, frame_.GetAddressOf());
        dc_->RSSetViewports(1, &view);
        dc_->PSSetShader(ps.Get(), nullptr, 0);
        dc_->PSSetSamplers(0, 1, sampler.GetAddressOf());
        dc_->OMSetBlendState(blend.Get(), nullptr, 0xffffffff);
        return S_OK;
    }
    void NoteLost(HRESULT hr) {   // (nobody misses an engine that was stopped)
        if ((hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) && !stop_) g_fxLost = true;
    }

    // Lays out and paints what falls, and puts the pictures in the atlas.
    bool MakeScene() {
        scene_ = MakeFall(p_, bw_, bh_, kFallScale, light_);
        // Shelf packing: pictures left to right, a new row when one is full.
        std::vector<POINT> cells;
        int atlasW = kAtlasW, cx = 0, cy = 0, rowH = 0;
        for (const CloudPicture& pic : scene_.pics) atlasW = std::max(atlasW, pic.w);
        for (const CloudPicture& pic : scene_.pics) {
            if (cx + pic.w > atlasW) { cx = 0; cy += rowH; rowH = 0; }
            cells.push_back({ cx, cy });
            cx += pic.w; rowH = std::max(rowH, pic.h);
        }
        const int atlasH = std::max(1, cy + rowH);
        std::vector<uint32_t> px(size_t(atlasW) * atlasH);
        for (size_t i = 0; i < cells.size(); ++i)
            for (int y = 0; y < scene_.pics[i].h; ++y)
                std::copy_n(&scene_.pics[i].px[size_t(y) * scene_.pics[i].w], scene_.pics[i].w, &px[(size_t(cells[i].y) + y) * atlasW + cells[i].x]);
        const CD3D11_TEXTURE2D_DESC td(DXGI_FORMAT_B8G8R8A8_UNORM, atlasW, atlasH, 1, 1, D3D11_BIND_SHADER_RESOURCE, D3D11_USAGE_IMMUTABLE);
        const D3D11_SUBRESOURCE_DATA data{ px.data(), (UINT)atlasW * 4, 0 };
        ComPtr<ID3D11Texture2D> atlas;
        ComPtr<ID3D11ShaderResourceView> view;
        HRESULT hr = d3d_->CreateTexture2D(&td, &data, &atlas);
        if (SUCCEEDED(hr)) hr = d3d_->CreateShaderResourceView(atlas.Get(), nullptr, &view);

        // The sprites, far first, near last. A tile smaller than the canvas is repeated until it covers it.
        for (const FallLayer& l : scene_.layers)
            for (const FallPiece& o : l.pieces) {
                const CloudPicture& pic = scene_.pics[o.pic];
                const int nx = std::max(1, (int)std::ceil((bw_ + pic.w) / l.tileW)), ny = std::max(1, (int)std::ceil((bh_ + pic.h) / l.tileH));
                Sprite s{};
                s.vx = (float)o.vx; s.vy = (float)o.vy; s.tileW = (float)l.tileW; s.tileH = (float)l.tileH;
                s.w = (float)pic.w; s.h = (float)pic.h; s.du = (float)pic.w / atlasW; s.dv = (float)pic.h / atlasH;
                s.u = (float)cells[o.pic].x / atlasW; s.v = (float)cells[o.pic].y / atlasH;
                s.amp0 = (float)o.sway[0].amp; s.rate0 = (float)o.sway[0].rate; s.amp1 = (float)o.sway[1].amp; s.rate1 = (float)o.sway[1].rate;
                for (int c = 0; c < nx * ny; ++c) {
                    s.copyX = (float)(c % nx * l.tileW); s.copyY = (float)(c / nx * l.tileH);
                    sprites_.push_back(s);
                }
            }
        const CD3D11_BUFFER_DESC vb((UINT)(std::max<size_t>(1, sprites_.size()) * sizeof(Sprite)), D3D11_BIND_VERTEX_BUFFER);
        if (SUCCEEDED(hr)) hr = d3d_->CreateBuffer(&vb, nullptr, &places_);
        if (FAILED(hr)) {
            Log(L"weatherfx: falling: pictures setup failed 0x%08X", hr);
            NoteLost(hr);
            return false;
        }
        for (CloudPicture& pic : scene_.pics) pic.px = {};   // (in the atlas now)
        const UINT stride = sizeof(Sprite), offset = 0;
        dc_->IASetVertexBuffers(0, 1, places_.GetAddressOf(), &stride, &offset);
        dc_->PSSetShaderResources(0, 1, view.GetAddressOf());
        return true;
    }

    void Main() {
        // A C++ exception (no memory for the pictures, or for the first frame's list) must not end the clock.
        try {
            Show();
        } catch (const std::exception&) { Log(L"weatherfx: falling: out of memory"); }
    }

    void Show() {
        if (!Init() || stop_ || !MakeScene() || stop_) return;
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        Log(L"weatherfx: falling: %zu pieces in %zu layers, drawn at %dx%d, %.0f Hz on the %s, ready after %.0f ms", scene_.Count(),
            scene_.layers.size(), bw_, bh_, kFallHz, hw_ ? L"GPU" : L"CPU (WARP)", 1000.0 * (now.QuadPart - t0_.QuadPart) / freq_.QuadPart);
        t0_ = now;
        running_ = true;
        if (Draw(0)) Run();   // (the first frame even while paused: there is something to show again)
    }

    // Writes where every piece is t seconds in. The shader goes on from there: its numbers are short ones, so they
    // must not grow with the hours.
    void Place(double t) {
        size_t n = 0;
        for (const FallLayer& l : scene_.layers)
            for (const FallPiece& o : l.pieces) {
                const CloudPicture& pic = scene_.pics[o.pic];
                const float x = (float)std::fmod(o.x + o.vx * t + pic.x, l.tileW), y = (float)std::fmod(o.y + o.vy * t + pic.y, l.tileH);
                const float a = (float)std::fmod(o.sway[0].rate * t + o.sway[0].phase, 2 * kPi), b = (float)std::fmod(o.sway[1].rate * t + o.sway[1].phase, 2 * kPi);
                do {   // and its copies
                    Sprite& s = sprites_[n++];
                    s.x = x; s.y = y; s.phase0 = a; s.phase1 = b;
                } while (n < sprites_.size() && (sprites_[n].copyX > 0 || sprites_[n].copyY > 0));
            }
        if (n) dc_->UpdateSubresource(places_.Get(), 0, nullptr, sprites_.data(), 0, 0);
        placed_ = t;
    }

    bool Draw(double t) {
        if (placed_ < 0 || t - placed_ > kPlaceSeconds) Place(t);
        const Frame f{ (float)bw_, (float)bh_, (float)(t - placed_), 0 };
        dc_->UpdateSubresource(frame_.Get(), 0, nullptr, &f, 0, 0);
        dc_->OMSetRenderTargets(1, target_.GetAddressOf(), nullptr);   // (Present takes it off)
        constexpr float kClear[4]{};
        dc_->ClearRenderTargetView(target_.Get(), kClear);
        dc_->DrawInstanced(4, (UINT)sprites_.size(), 0, 0);
        const HRESULT hr = swap_->Present(0, 0);
        if (FAILED(hr)) {
            Log(L"weatherfx: frame failed 0x%08X", hr);
            NoteLost(hr);
            return false;
        }
        return true;
    }

    void Run() {
        const LONGLONG period = freq_.QuadPart / (LONGLONG)kFallHz;   // QPC ticks per frame
        LONGLONG next = t0_.QuadPart + period, busy = 0, since = t0_.QuadPart;
        int frames = 0;
        auto report = [&](const wchar_t* why) {
            LARGE_INTEGER now; QueryPerformanceCounter(&now);
            const double secs = double(now.QuadPart - since) / freq_.QuadPart;
            if (frames) Log(L"weatherfx: falling %s: %d frames in %.1f s (%.1f fps), %.2f ms each", why, frames, secs,
                            frames / std::max(secs, 1e-3), 1000.0 * busy / freq_.QuadPart / frames);
            frames = 0; busy = 0; since = now.QuadPart;
        };
        while (!stop_) {
            if (paused_) {   // hidden: no frames at all until shown again or stopped
                report(L"paused");
                WaitForSingleObject(wake_, INFINITE);
                LARGE_INTEGER now; QueryPerformanceCounter(&now);
                next = since = now.QuadPart;
                continue;
            }
            LARGE_INTEGER now; QueryPerformanceCounter(&now);
            if (next > now.QuadPart) {
                LARGE_INTEGER due;   // relative, in 100 ns units
                due.QuadPart = -std::max<LONGLONG>(1, (next - now.QuadPart) * 10000000 / freq_.QuadPart);
                SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE);
                const HANDLE hs[2] = { wake_, timer_ };
                if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) == WAIT_OBJECT_0) continue;   // stop or pause
                QueryPerformanceCounter(&now);
            }
            // Late by more than a frame (a busy CPU): skip ahead rather than catch up.
            next = std::max(next + period, now.QuadPart + period / 2);
            if (!Draw(double(now.QuadPart - t0_.QuadPart) / freq_.QuadPart)) break;
            LARGE_INTEGER done; QueryPerformanceCounter(&done);
            busy += done.QuadPart - now.QuadPart;
            ++frames;
        }
        report(L"stopped");
        CancelWaitableTimer(timer_);
    }

    HWND hwnd_;
    const Params p_;
    const bool light_;
    const int bw_, bh_;
    std::atomic<bool> stop_{ false }, paused_{ false }, running_{ false };   // running: set up, drawing frames
    HANDLE surface_ = nullptr;   // the composition surface the swap chain draws into
    bool hw_ = false;
    ComPtr<IDXGISwapChain1> swap_;
    ComPtr<ID3D11Device> d3d_;
    ComPtr<ID3D11DeviceContext> dc_;
    ComPtr<ID3D11RenderTargetView> target_;
    ComPtr<ID3D11Buffer> frame_, places_;
    FallScene scene_;
    // As fall.hlsl reads them.
    struct Frame { float canvasW, canvasH, time, unused; };
    struct Sprite { float x, y, vx, vy, tileW, tileH, copyX, copyY, w, h, du, dv, u, v, phase0, phase1, amp0, rate0, amp1, rate1; };
    std::vector<Sprite> sprites_;   // the pieces, each with its copies after it
    double placed_ = -1;            // when their places were last written
    HANDLE thread_ = nullptr, wake_ = nullptr, timer_ = nullptr;
    LARGE_INTEGER freq_{}, t0_{};
};

bool BuildFall(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes, HWND hwnd) {
    const int bw = std::max(16, (int)std::ceil(p.width * kFallScale)), bh = std::max(16, (int)std::ceil(p.height * kFallScale));
    const auto engine = std::make_shared<FallEngine>(hwnd, p, OnLight(p), bw, bh);
    ComPtr<IUnknown> hold;
    hold.Attach(new AtRelease([engine] { engine->Stop(); }));   // emptying the layer stops the drawing
    ComPtr<IUnknown> content;
    if (!engine->Start(dcomp, &content)) return false;
    bytes += size_t(bw) * bh * 4 * 2;

    // One visual shows the swap chain, enlarged to the monitor.
    ComPtr<IDCompositionVisual> v;
    ComPtr<IDCompositionScaleTransform> st;
    if (FAILED(dcomp->CreateVisual(&v)) || FAILED(dcomp->CreateScaleTransform(&st))) return false;
    st->SetScaleX((float)(double(p.width) / bw)); st->SetScaleY((float)(double(p.height) / bh));
    v->SetTransform(st.Get());
    v->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
    if (FAILED(v->SetContent(content.Get())) || FAILED(layer->AddVisual(v.Get(), TRUE, nullptr))) return false;
    keep.push_back(v); keep.push_back(st); keep.push_back(content); keep.push_back(hold);
    return true;
}

// ---- Fog: mist low down, drifting slowly. ----
// Fog hides the distance rather than filling the sky: two layers of mist over the lower part of the
// screen (where the land would be), denser toward the bottom. Each is one picture as wide as its loop
// (clouds.cpp paints it); the near one drifts faster, so the mist keeps changing shape. A light
// wallpaper gets a faint even veil below them too. A dark one doesn't: it would turn black grey all
// over the screen, which shows most on an OLED. The mist lies lower there too, for more true black.
constexpr double kFogScale = 0.25;   // picture px per screen px: mist has no fine detail

// The even veil: a tiny solid surface stretched over the monitor. *out: its visual.
bool BuildVeil(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, COLORREF color, double alpha,
               size_t& bytes, IDCompositionVisual** out = nullptr) {
    auto surface = NewSurface(dcomp, 8, 8);
    if (!surface) return false;
    {
        ComPtr<ID2D1DeviceContext> dc;
        if (!Begin(surface.Get(), 8, 8, dc)) return false;
        dc->Clear(Color(color, (float)std::min(alpha, 0.4)));
        if (!End(surface.Get(), dc.Get())) return false;
    }
    keep.push_back(surface);
    bytes += 8 * 8 * 4;
    ComPtr<IDCompositionVisual> veil;
    ComPtr<IDCompositionScaleTransform> vs;
    if (FAILED(dcomp->CreateVisual(&veil)) || FAILED(dcomp->CreateScaleTransform(&vs))) return false;
    vs->SetScaleX((float)(p.width / 8.0)); vs->SetScaleY((float)(p.height / 8.0));
    veil->SetContent(surface.Get());
    veil->SetTransform(vs.Get());
    if (FAILED(layer->AddVisual(veil.Get(), TRUE, nullptr))) return false;
    keep.push_back(veil); keep.push_back(vs);
    if (out) *out = veil.Get();
    return true;
}

bool BuildFog(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes) {
    const double W = p.width, H = p.height, k = p.dpi / 96.0, gain = p.opacity / 0.4;
    // Fog lightens: the shape colour pulled toward white, mid-grey (a bright wallpaper) further.
    const bool grey = Luminance(p.color) < 0.6;
    auto pale = [&](BYTE v) { return (BYTE)std::lround(v + (255 - v) * (grey ? 0.65 : 0.5)); };
    const COLORREF col = RGB(pale(GetRValue(p.color)), pale(GetGValue(p.color)), pale(GetBValue(p.color)));
    const double dens = std::clamp((double)p.density, 0.5, 1.6);

    IDCompositionVisual* below = nullptr;
    if (grey && !BuildVeil(dcomp, layer, keep, p, col, 0.07 * gain * dens, bytes, &below)) return false;
    if (p.style == Style::Paper) {
        ComPtr<IDCompositionVisual> banks;
        if (FAILED(dcomp->CreateVisual(&banks)) || FAILED(layer->AddVisual(banks.Get(), TRUE, below))) return false;
        keep.push_back(banks);
        return BuildPaper(dcomp, banks.Get(), keep, p, bytes);
    }

    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    Rng rng(p.seed ^ 0xF06u);
    const CloudPainter painter;
    struct Mist { double period, height, speed, alpha; };   // of the screen's width, of its height, DIPs/s, opacity
    const double drift = std::clamp(std::abs(p.windVx) * 0.1, 4.0, 25.0), sign = p.windVx < 0 ? -1 : 1;
    const Mist kMist[] = { { 1.5, grey ? 0.52 : 0.36, drift * 0.6, grey ? 0.34 : 0.15 },   // far
                           { 1.2, grey ? 0.36 : 0.25, drift, grey ? 0.46 : 0.17 } };       // near
    for (const Mist& m : kMist) {
        const double P = W * m.period, top = H * (1 - m.height);
        const int w = std::max(16, (int)std::lround(P * kFogScale)), h = std::max(16, (int)std::lround(H * m.height * kFogScale));
        const CloudPicture pic = painter.PaintFog(w, h, P / (H * m.height), col, std::min(m.alpha * gain * dens, 0.8),
                                                  rng.Range(0, 256), rng.Range(0, 256));
        auto surface = PictureSurface(dcomp, pic);
        if (!surface) return false;
        keep.push_back(surface);
        bytes += pic.px.size() * 4;

        ComPtr<IDCompositionVisual> layerV;
        if (FAILED(dcomp->CreateVisual(&layerV))) return false;
        auto x = LinearLoop(dcomp, sign > 0 ? -P : 0, sign > 0 ? 0 : -P, P / (m.speed * k));
        if (!x) return false;
        layerV->SetOffsetX(x.Get());
        layerV->SetOffsetY((float)top);
        if (FAILED(layer->AddVisual(layerV.Get(), TRUE, below))) return false;
        below = layerV.Get();
        keep.push_back(layerV); keep.push_back(x);
        // Two side by side cover the screen at every offset in [-P, 0]. They overlap nowhere: the
        // border mode is hard, or the seam between them would show as a fine line.
        for (int copy = 0; copy < 2; ++copy) {
            ComPtr<IDCompositionVisual> v;
            ComPtr<IDCompositionScaleTransform> st;
            if (FAILED(dcomp->CreateVisual(&v)) || FAILED(dcomp->CreateScaleTransform(&st))) return false;
            st->SetScaleX((float)(P / w)); st->SetScaleY((float)(H * m.height / h));
            v->SetContent(surface.Get());
            v->SetTransform(st.Get());
            v->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
            v->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD);
            v->SetOffsetX((float)(copy * P));
            if (FAILED(layerV->AddVisual(v.Get(), TRUE, nullptr))) return false;
            keep.push_back(v); keep.push_back(st);
        }
    }
    QueryPerformanceCounter(&t1);
    Log(L"weatherfx: fog: %s2 layers of mist, drawn in %.0f ms, drift %.0f DIP/s", grey ? L"veil + " : L"", 1000.0 * (t1.QuadPart - t0.QuadPart) / f.QuadPart,
        sign * drift);
    return true;
}

// ---- Lightning: a soft glow in the sky behind the clouds, now and then. ----
// Not a full-screen flash (harsh to work next to, and photosensitivity guidance allows at most
// three flashes a second): one gentle pulse, 80 ms up and ~450 ms down, at most once every
// 6 s, somewhere along the top, lighting the clouds from behind. The whole schedule (StormFlashes) is baked
// into one long repeating animation, so lightning costs no wake-ups either.
// Paper: a bolt out of the clouds instead, on the same schedule.
constexpr int kGlow = 256;

bool BuildLightning(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes) {
    const double W = p.width, H = p.height;
    const bool paper = p.style == Style::Paper;
    ComPtr<IDCompositionSurface> glow;
    SkySprite bolt;
    if (paper) {
        bolt = PaintPaperBolt(SkyUnit(p.width, p.height), OnLight(p) ? RGB(232, 164, 60) : RGB(250, 214, 140));
        glow = PictureSurface(dcomp, bolt.pic);
        if (!glow) return false;
        bytes += bolt.pic.px.size() * 4;
    } else {
        glow = NewSurface(dcomp, kGlow, kGlow);
        if (!glow) return false;
        ComPtr<ID2D1DeviceContext> dc;
        if (!Begin(glow.Get(), kGlow, kGlow, dc)) return false;
        // Brightest at the top centre, fading out downwards and sideways; a cool white whatever
        // the wallpaper, since lightning lights things up, and bluer in a dark sky.
        const COLORREF c = OnLight(p) ? RGB(235, 240, 255) : RGB(208, 224, 255);
        const D2D1_GRADIENT_STOP gs[4] = { { 0.f, Color(c, 1.f) }, { 0.38f, Color(c, 0.48f) }, { 0.7f, Color(c, 0.14f) }, { 1.f, Color(c, 0.f) } };
        ComPtr<ID2D1GradientStopCollection> stops;
        ComPtr<ID2D1RadialGradientBrush> brush;
        if (SUCCEEDED(dc->CreateGradientStopCollection(gs, 4, &stops)) &&
            SUCCEEDED(dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(kGlow / 2.f, 0), {}, kGlow / 2.f, (float)kGlow), stops.Get(), &brush)))
            dc->FillRectangle(D2D1::RectF(0, 0, (float)kGlow, (float)kGlow), brush.Get());
        if (!End(glow.Get(), dc.Get()) || !brush) return false;
        bytes += size_t(kGlow) * kGlow * 4;
    }
    keep.push_back(glow);

    // On a bright wallpaper the glow lies over dark storm clouds and has a pale sky around it, so
    // it needs more strength to read as a flash.
    const double gain = p.opacity / 0.4 * (OnLight(p) && !paper ? 1.5 : 1.0);
    // The visual's left edge for a flash centred on x.
    const double left = paper ? bolt.pic.x : -W * 0.6;
    const Storm storm = StormFlashes(p.flashEvery, p.seed);
    std::vector<Seg> op, xs;
    double last = 0;
    for (const Flash& f : storm.flashes) {
        const double t = f.at, up = f.up, down = f.down, x = f.x * W;
        const double peak = paper ? std::min(0.85 * gain, 0.95) : std::min(f.strength * gain, 0.8);
        op.push_back({ last, t - last, { 0, 0, 0, 0 } });                       // dark
        op.push_back({ t, up, { 0, peak / up, 0, 0 } });                       // rise
        op.push_back({ t + up, down, { peak, -2 * peak / down, peak / (down * down), 0 } });   // ease out to 0
        xs.push_back({ last, t + up + down - last, { x + left, 0, 0, 0 } });    // moved while dark
        last = t + up + down;
    }
    op.push_back({ last, storm.period - last, { 0, 0, 0, 0 } });
    xs.push_back({ last, storm.period - last, { xs.empty() ? 0 : xs.back().c[0], 0, 0, 0 } });

    ComPtr<IDCompositionVisual> v;
    ComPtr<IDCompositionScaleTransform> st;
    ComPtr<IDCompositionEffectGroup> fx;
    if (FAILED(dcomp->CreateVisual(&v)) || FAILED(dcomp->CreateScaleTransform(&st)) || FAILED(dcomp->CreateEffectGroup(&fx)))
        return false;
    auto opacity = Loop(dcomp, op, storm.period, 0), offX = Loop(dcomp, xs, storm.period, 0);
    if (!opacity || !offX) return false;
    st->SetScaleX((float)(paper ? 1 / bolt.q : W * 1.2 / kGlow));
    st->SetScaleY((float)(paper ? 1 / bolt.q : H * 0.75 / kGlow));
    if (paper) v->SetOffsetY((float)(0.23 * std::min(W, H) + bolt.pic.y));   // its top behind the near clouds
    v->SetContent(glow.Get());
    v->SetTransform(st.Get());
    fx->SetOpacity(opacity.Get());
    v->SetEffect(fx.Get());
    v->SetOffsetX(offX.Get());
    if (FAILED(layer->AddVisual(v.Get(), TRUE, nullptr))) return false;
    keep.push_back(v); keep.push_back(st); keep.push_back(fx); keep.push_back(opacity); keep.push_back(offX);
    Log(L"weatherfx: lightning: %zu flashes per %.0f s", storm.flashes.size(), storm.period);
    return true;
}

// ---- Paper's snow, and the ice pellets of its sleet: crisp round shapes in three depth layers. ----
// Drawn once into tiles that DWM scrolls. Near flakes are bigger, faster and sway wider than far ones.
// Flakes stay clear of the tile's left and right edges, so each column of tiles can sway on
// its own phase (no flake is cut between two columns) and the layer never moves in lockstep.
struct SnowLayer { int tileW, tileH; double speed, rMin, rMax, alpha, perMP, sway, swayPeriod; };
// Few and big (wide tiles: with so few, a repeat would show).
constexpr SnowLayer kPaperSnow[] = {   // far .. near
    {  980, 701, 32, 3.0,  5.0, 0.50, 30, 14, 6.5 },
    { 1060, 787, 46, 4.2,  7.0, 0.62, 17, 18, 5.3 },
    { 1140, 859, 64, 6.0, 10.0, 0.72,  8, 22, 4.4 },
};
// Sleet's ice pellets: small, hard and fast, barely swaying; sparse among the short streaks.
constexpr SnowLayer kPellets[] = {
    { 500, 509, 210, 1.5, 2.2, 0.75, 80, 2, 2.5 },
    { 540, 613, 300, 2.1, 3.0, 0.90, 45, 3, 2.1 },
    { 580, 727, 420, 2.8, 4.0, 1.00, 20, 4, 1.7 },
};

bool BuildPaperSnow(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes,
               bool pellets = false) {
    // Over a light wallpaper they are white, each with a soft shadow that keeps it visible there.
    const bool white = OnLight(p);
    const COLORREF color = white ? RGB(255, 255, 255) : p.color;
    constexpr double kFlakeShadow = 1.6;   // its shadow's radius, of the flake's
    const double k = p.dpi / 96.0, gain = p.opacity / 0.4 * (white ? 1.4 : 1);
    const double ts = std::min(k, 1.25), f = k / ts;   // as rain: tiles at <= 125 %, enlarged on screen
    Rng rng(p.seed ^ (pellets ? 0x1CEu : 0x5A0Bu));
    IDCompositionVisual* belowLayer = nullptr;
    int total = 0;
    for (const SnowLayer& L : pellets ? kPellets : kPaperSnow) {
        const int W = std::max(16, (int)std::lround(L.tileW * ts)), H = std::max(16, (int)std::lround(L.tileH * ts));
        const double Ws = W * f, Hs = H * f;
        const double vy = L.speed * k;
        // Snow is light: the wind carries it further sideways than rain, slower layers lean more.
        const double vx = std::clamp(p.windVx * k * 0.5, -vy * 1.2, vy * 1.2);
        const int count = (int)std::lround(p.density * (double(W) * H / 1e6) * L.perMP);
        const double margin = L.rMax * ts * (white ? kFlakeShadow : 1) + 1;

        auto tile = NewSurface(dcomp, W, H);
        if (!tile) return false;
        {
            ComPtr<ID2D1DeviceContext> dc;
            if (!Begin(tile.Get(), W, H, dc)) return false;
            const float a = (float)std::min(L.alpha * gain, 1.0);
            const D2D1_GRADIENT_STOP gs[3] = { { 0.f, Color(color, a) }, { 0.92f, Color(color, a) }, { 1.f, Color(color, 0.f) } };   // flat up to the edge
            const D2D1_GRADIENT_STOP dark[2] = { { 0.4f, Color(RGB(16, 20, 48), a * 0.34f) }, { 1.f, Color(RGB(16, 20, 48), 0.f) } };
            ComPtr<ID2D1GradientStopCollection> stops, darkStops;
            ComPtr<ID2D1RadialGradientBrush> brush, shadow;
            HRESULT hr = dc->CreateGradientStopCollection(gs, 3, &stops);
            if (SUCCEEDED(hr)) hr = dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1, 1),
                                                                  stops.Get(), &brush);
            if (SUCCEEDED(hr) && white) {
                hr = dc->CreateGradientStopCollection(dark, 2, &darkStops);
                if (SUCCEEDED(hr)) hr = dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1, 1),
                                                                      darkStops.Get(), &shadow);
            }
            if (SUCCEEDED(hr)) {
                for (int i = 0; i < count; ++i) {
                    const double x = rng.Range(margin, W - margin), y = rng.Range(0, H);
                    const float r = (float)(rng.Range(L.rMin, L.rMax) * ts);
                    (void)rng.Unit();   // (keeps the flakes where they were)
                    brush->SetRadiusX(r); brush->SetRadiusY(r);
                    // Wrapped vertically only: the tile scrolls down; sideways it never wraps.
                    for (int oy = -1; oy <= 1; ++oy) {
                        const D2D1_POINT_2F c = D2D1::Point2F((float)x, (float)(y + oy * H));
                        if (shadow) {
                            const float s = r * (float)kFlakeShadow;
                            const D2D1_POINT_2F low = D2D1::Point2F(c.x, c.y + 0.3f * r);   // the light comes from above
                            shadow->SetCenter(low); shadow->SetRadiusX(s); shadow->SetRadiusY(s);
                            dc->FillEllipse(D2D1::Ellipse(low, s, s), shadow.Get());
                        }
                        brush->SetCenter(c);
                        dc->FillEllipse(D2D1::Ellipse(c, r, r), brush.Get());
                    }
                }
            } else {
                Log(L"weatherfx: snow: brush setup failed 0x%08X", hr);
            }
            if (!End(tile.Get(), dc.Get()) || FAILED(hr)) return false;
        }
        keep.push_back(tile);
        bytes += size_t(W) * H * 4;

        // Layer (screen px, scrolled down one tile per loop and drifting with the wind), scaled
        // by f; inside it one visual per column (tile px) swaying on its own phase.
        ComPtr<IDCompositionVisual> lv;
        if (FAILED(dcomp->CreateVisual(&lv))) return false;
        keep.push_back(lv);
        if (f > 1.001) {
            ComPtr<IDCompositionScaleTransform> st;
            if (FAILED(dcomp->CreateScaleTransform(&st))) return false;
            st->SetScaleX((float)f); st->SetScaleY((float)f);
            lv->SetTransform(st.Get());
            keep.push_back(st);
        }
        const bool drift = std::fabs(vx) > 1;
        const int cols = (int)std::ceil(p.width / Ws) + 2, rows = (int)std::ceil(p.height / Hs) + 2;
        const double amp = L.sway * ts;   // tile px
        const bool stagger = !drift;   // each column starts at its own height, so the few flakes don't line up
        IDCompositionVisual* belowCol = nullptr;
        for (int i = 0; i < cols; ++i) {
            ComPtr<IDCompositionVisual> col;
            if (FAILED(dcomp->CreateVisual(&col))) return false;
            // A drifting layer loops sideways by one column, so all columns must sway alike or
            // the loop would show a jump; still air lets each column keep its own phase.
            const double phase = drift ? 0 : rng.Range(0, L.swayPeriod);
            auto sx = Loop(dcomp, { Smooth(0, L.swayPeriod / 2, i * W - amp, i * W + amp),
                                    Smooth(L.swayPeriod / 2, L.swayPeriod / 2, i * W + amp, i * W - amp) },
                           L.swayPeriod, phase);
            if (!sx) return false;
            col->SetOffsetX(sx.Get());
            if (stagger) col->SetOffsetY((float)-rng.Range(0, H));
            keep.push_back(col); keep.push_back(sx);
            IDCompositionVisual* below = nullptr;
            for (int j = 0; j < rows + stagger; ++j) {
                ComPtr<IDCompositionVisual> v;
                if (FAILED(dcomp->CreateVisual(&v))) return false;
                v->SetContent(tile.Get());
                v->SetOffsetY((float)(j * H));
                if (FAILED(col->AddVisual(v.Get(), TRUE, below))) return false;
                below = v.Get();
                keep.push_back(v);
            }
            if (FAILED(lv->AddVisual(col.Get(), TRUE, belowCol))) return false;
            belowCol = col.Get();
        }
        auto ay = LinearLoop(dcomp, -Hs, 0, Hs / vy);
        if (!ay) return false;
        lv->SetOffsetY(ay.Get());
        keep.push_back(ay);
        if (drift) {
            auto ax = vx > 0 ? LinearLoop(dcomp, -Ws, 0, Ws / vx) : LinearLoop(dcomp, 0, -Ws, Ws / -vx);
            if (!ax) return false;
            lv->SetOffsetX(ax.Get());
            keep.push_back(ax);
        } else {
            lv->SetOffsetX((float)(-Ws / 2));
        }
        if (FAILED(layer->AddVisual(lv.Get(), TRUE, belowLayer))) return false;
        belowLayer = lv.Get();
        total += count;
        Log(L"weatherfx: snow layer %dx%d px, %d flakes, %dx%d tiles, %.0f px/s, drift %.0f px/s",
            W, H, count, cols, rows, vy, vx);
    }
    Log(L"weatherfx: snow: %d flakes in 3 layers", total);
    return true;
}

// At night the sky is quieter: shapes a quarter fainter and a little bluer.
Params AtNight(Params p) {
    if (p.isDay) return p;
    p.opacity *= 0.75f;
    auto cool = [](BYTE v, BYTE to) { return (BYTE)std::lround(v + (to - v) * 0.25); };
    p.color = RGB(cool(GetRValue(p.color), 0x70), cool(GetGValue(p.color), 0x84), cool(GetBValue(p.color), 0xB0));
    return p;
}

// The effect p paints its sky (PaintSky): all but the Smooth style's fog, which is quick to draw.
bool HasSky(const Params& p) {
    return p.kind != Kind::None && (p.kind != Kind::Fog || p.style == Style::Paper);
}

// What the effect p (after AtNight) has in its sky: its own clouds, or the cover its rain or snow falls from.
Params SkyFor(Params p) {
    if (p.kind == Kind::Rain || p.kind == Kind::Snow) {
        const bool storm = p.kind == Kind::Rain, paper = p.style == Style::Paper;
        p.density = (float)std::clamp(0.9 + 0.5 * p.density, 1.0, 1.6);   // light: broken; heavy: overcast
        if (storm && !paper) p.color = StormColor(p.color);
        if (!storm || !paper) p.kind = Kind::Clouds;   // (Paper's storm clouds take their tone from CloudTone)
    }
    return p;
}

}   // namespace

std::wstring Describe(const Params& p) {
    static const wchar_t* kNames[] = { L"none", L"clouds", L"rain", L"snow", L"fog", L"sun" };
    const int kind = std::clamp((int)p.kind, 0, 5);
    wchar_t flashes[24] = L"", buf[160];
    if (p.lightning) swprintf_s(flashes, L"+lightning%d", (int)std::lround(p.flashEvery));
    swprintf_s(buf, L"%s%s%s%s%s%s%s %dx%d@%ddpi #%02X%02X%02X a%d w%d d%d s%u", kNames[kind],
               p.style == Style::Paper ? L"+paper" : L"",
               p.icy ? L"+icy" : L"", p.fine ? L"+fine" : L"", p.hail ? L"+hail" : L"", p.left ? L"+left" : L"", flashes, p.width, p.height,
               (int)std::lround(p.dpi), GetRValue(p.color), GetGValue(p.color), GetBValue(p.color),
               (int)std::lround(p.opacity * 100), (int)std::lround(p.windVx), (int)std::lround(p.density * 100), p.seed);
    return buf;
}

void PaintInBackground(HWND notify, UINT msg) {
    g_paintNotify = notify;
    g_paintMsg = msg;
}

bool Ready(const Params& day) {
    if (!g_paintNotify || day.width <= 0 || day.height <= 0 || !HasSky(day)) return true;
    const Params p = SkyFor(AtNight(day));
    bool ready = false, start = false;
    AcquireSRWLockExclusive(&g_paintLock);
    if (Painting* g = FindPainting(p)) {
        ready = g->scene != nullptr;
        if (!ready) g->wanted = true;
    } else {
        g_paintings.push_back({ p });
        start = !g_painterRuns;
        g_painterRuns = true;
    }
    ReleaseSRWLockExclusive(&g_paintLock);
    if (!start) return ready;
    if (HANDLE t = CreateThread(nullptr, 0, PainterMain, nullptr, 0, nullptr)) { CloseHandle(t); return false; }
    Log(L"weatherfx: no painting thread (%lu); painting on the clock's thread", GetLastError());
    AcquireSRWLockExclusive(&g_paintLock);
    g_painterRuns = false;
    g_paintings.clear();
    ReleaseSRWLockExclusive(&g_paintLock);
    return true;
}

void DropUnused() {
    AcquireSRWLockExclusive(&g_paintLock);
    std::erase_if(g_paintings, [](const Painting& g) { return !g.wanted; });
    for (Painting& g : g_paintings) g.wanted = false;
    ReleaseSRWLockExclusive(&g_paintLock);
}

bool Show(ClockRenderer& r, HWND hwnd, const Params& day, double fadeSeconds) {
    const Params p = AtNight(day);
    Keep* keep = nullptr;
    IDCompositionVisual* layer = r.FxLayer(hwnd, &keep);
    IDCompositionDevice* dcomp = r.Dcomp();
    if (!layer || !keep || !dcomp) { Log(L"weatherfx: no composition layer"); return false; }
    Reset(layer, keep);
    if (p.kind == Kind::None || p.width <= 0 || p.height <= 0) return r.Commit();

    size_t bytes = 0;
    bool ok;
    const bool paper = p.style == Style::Paper;
    const Params sky = SkyFor(p);
    auto clouds = [&](IDCompositionVisual* parent) {
        return paper ? BuildPaper(dcomp, parent, *keep, sky, bytes) : BuildClouds(dcomp, parent, *keep, sky, bytes);
    };
    if (p.kind == Kind::Clouds) {
        ok = clouds(layer);
    } else if (p.kind == Kind::Sun) {
        ok = BuildSun(dcomp, layer, *keep, p, bytes, hwnd);
    } else if (p.kind == Kind::Fog) {
        ok = BuildFog(dcomp, layer, *keep, p, bytes);
    } else {
        // Rain and snow fall from a cloud cover: the particles in one container, the clouds in a
        // second one explicitly above it (so they hide where the particles start).
        ComPtr<IDCompositionVisual> fall, cover;
        ok = SUCCEEDED(dcomp->CreateVisual(&fall)) && SUCCEEDED(dcomp->CreateVisual(&cover)) &&
             SUCCEEDED(layer->AddVisual(fall.Get(), TRUE, nullptr)) &&
             SUCCEEDED(layer->AddVisual(cover.Get(), TRUE, fall.Get()));
        if (ok) {
            keep->push_back(fall); keep->push_back(cover);
            Params particles = p;
            if (p.kind == Kind::Rain) {
                // On a bright wallpaper mid-grey streaks would vanish: they take the storm tone too.
                if (OnLight(p)) particles.color = StormColor(p.color);
                ok = BuildFall(dcomp, fall.Get(), *keep, particles, bytes, hwnd);
                if (ok && p.icy && paper) {   // Paper's sleet: ice pellets among the dashes, in their own container
                    ComPtr<IDCompositionVisual> ice;
                    Params pel = particles;
                    // Bright ice on a dark wallpaper; on a bright one the icy streak tone carries it.
                    if (!OnLight(p)) pel.color = RGB(0xF4, 0xFA, 0xFF);
                    ok = SUCCEEDED(dcomp->CreateVisual(&ice)) && SUCCEEDED(layer->AddVisual(ice.Get(), TRUE, fall.Get())) &&
                         BuildPaperSnow(dcomp, ice.Get(), *keep, pel, bytes, true);
                    if (ice) keep->push_back(ice);
                }
                if (ok && p.lightning) {
                    // On a dark wallpaper, between the rain and the clouds: it lights them from behind.
                    // On a bright one a pale glow behind them vanishes into the sky, so it goes over
                    // the dark storm clouds instead and lights them up.
                    // Paper's bolt always comes out from behind the clouds.
                    IDCompositionVisual* below = OnLight(p) && !paper ? cover.Get() : fall.Get();
                    ComPtr<IDCompositionVisual> storm;
                    ok = SUCCEEDED(dcomp->CreateVisual(&storm)) && SUCCEEDED(layer->AddVisual(storm.Get(), TRUE, below)) &&
                         BuildLightning(dcomp, storm.Get(), *keep, p, bytes);
                    if (storm) keep->push_back(storm);
                }
            } else {
                // Snow clouds keep the plain cloud tone.
                ok = paper ? BuildPaperSnow(dcomp, fall.Get(), *keep, particles, bytes)
                           : BuildFall(dcomp, fall.Get(), *keep, particles, bytes, hwnd);
            }
            ok = ok && clouds(cover.Get());
        }
    }
    if (ok && fadeSeconds > 0) {
        // One effect group on the container fades the whole scene in (nested groups multiply).
        ComPtr<IDCompositionEffectGroup> fx;
        auto fade = Ease(dcomp, fadeSeconds, 0.f, 1.f);
        ok = fade && SUCCEEDED(dcomp->CreateEffectGroup(&fx)) && SUCCEEDED(fx->SetOpacity(fade.Get())) &&
             SUCCEEDED(layer->SetEffect(fx.Get()));
        if (ok) { keep->push_back(fx); keep->push_back(fade); }
        else Log(L"weatherfx: fade-in setup failed");
    }
    if (!ok) {
        // Never leave a half-built scene on screen.
        Log(L"weatherfx: %s failed; layer cleared", Describe(p).c_str());
        Reset(layer, keep);
        r.Commit();
        return false;
    }
    Log(L"weatherfx: showing %s, %zu objects, surfaces ~%zu KB, fade %.1f s",
        Describe(p).c_str(), keep->size(), bytes / 1024, fadeSeconds);
    return r.Commit();
}

void SetPaused(HWND hwnd, bool paused) {
    for (FallEngine* e : g_fallEngines)
        if (e->Hwnd() == hwnd) e->SetPaused(paused);
}

void Turn(ClockRenderer& r, HWND hwnd) {
    IDCompositionDevice* dcomp = r.Dcomp();
    bool turned = false;
    for (Turning& t : g_turning) {
        if (t.hwnd != hwnd || !dcomp) continue;
        // Kept near 0, so the angle stays exact however long the sun shines.
        const double from = t.cog ? 0 : std::fmod(t.angle, 360), to = from + t.step;
        auto turn = Ease(dcomp, kTurnSeconds, (float)from, (float)to);
        if (!turn || FAILED(t.rotate->SetAngle(turn.Get()))) continue;
        t.angle = to;
        turned = true;
    }
    if (turned) r.Commit();
}

bool TakeDeviceLost() { return g_fxLost.exchange(false); }

void Clear(ClockRenderer& r, HWND hwnd) {
    Keep* keep = nullptr;
    IDCompositionVisual* layer = r.FxLayer(hwnd, &keep);
    if (!layer || !keep) return;
    Reset(layer, keep);
    r.Commit();
}

}   // namespace weatherfx
