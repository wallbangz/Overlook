#include "weatherfx.h"
#include "clouds.h"
#include "render.h"
#include <d2d1_1helper.h>
#include <d2d1_3.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <algorithm>
#include <memory>
#include <thread>
#include <vector>

// Everything here runs once per Show(): shapes are drawn into a few composition surfaces, then
// bound to looping DirectComposition animations. DWM evaluates the curves each frame; this
// process never wakes for the effect. Rain is the exception (RainEngine below): its streaks are
// drawn by this process at 60 Hz into one swap chain, which costs DWM far less than three
// full-screen tile layers animated at the display's refresh rate.
namespace weatherfx {
namespace {

std::atomic<bool> g_fxLost{ false };   // a rain engine's device failed: TakeDeviceLost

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

// One-shot fade (same curve as ClockRenderer::Ease, which is private).
ComPtr<IDCompositionAnimation> Fade(IDCompositionDevice* dc, double T, float from, float to) {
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

void Reset(IDCompositionVisual* layer, Keep* keep) {
    layer->RemoveAllVisuals();
    layer->SetEffect(nullptr);
    keep->clear();
}

double Luminance(COLORREF c) {   // rough, gamma-encoded: only to tell light shapes from dark ones
    return (0.2126 * GetRValue(c) + 0.7152 * GetGValue(c) + 0.0722 * GetBValue(c)) / 255;
}

// ---- Clouds: soft cumulus drifting with the wind across the top of the screen. ----
// clouds.cpp lays them out and paints each as one picture, its noise and shading included. The whole
// set drifts sideways, periodic in X so the loop never shows a seam, and each cloud slowly swells
// and settles. No per-cloud effect groups: DWM only moves and scales a few bitmaps.
constexpr double kCloudR0 = 192;                 // a cloud's body size in its picture, px (at most 1:1)

double CloudPeriod(const Params& p) { return p.width * 1.5; }   // px: wider than the screen plus the widest cloud
double CloudScale(const Cloud& c) { return std::min(1.0, kCloudR0 / std::max(c.r0, 1.0)); }   // picture px per screen px

// A sky's clouds, laid out and painted.
struct CloudScene {
    std::vector<Cloud> clouds;
    std::vector<CloudPicture> pics;   // one per cloud
    Rng rng{ 0 };                     // as the layout left it, for the clouds' motion
    double ms = 0;                    // what the painting took
};

// Slow, and touches nothing shared: runs on any thread. background: gives way to everything else.
std::shared_ptr<const CloudScene> PaintClouds(const Params& p, bool background) {
    auto scene = std::make_shared<CloudScene>();
    scene->rng = Rng(p.seed);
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

    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    const std::vector<Cloud>& clouds = scene->clouds;
    std::vector<CloudPicture>& pics = scene->pics;
    pics.resize(clouds.size());
    {
        const CloudPainter painter;
        std::atomic<size_t> nextCloud{ 0 };
        auto work = [&] {
            if (background) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            for (size_t i; (i = nextCloud++) < clouds.size();) pics[i] = painter.Paint(clouds[i], CloudScale(clouds[i]), lit, shade, alpha);
        };
        std::vector<std::jthread> helpers;
        for (unsigned i = std::clamp(std::thread::hardware_concurrency(), 1u, 8u); i > 1; --i) helpers.emplace_back(work);
        work();
    }   // (the helpers are joined here)
    QueryPerformanceCounter(&t1);
    scene->ms = 1000.0 * (t1.QuadPart - t0.QuadPart) / f.QuadPart;
    return scene;
}

// ---- The painting thread (PaintInBackground): it runs while there is a sky to paint, then ends. ----
struct Painting {
    Params p;                                  // of the clouds (CloudsFor)
    std::shared_ptr<const CloudScene> scene;   // null until painted
    bool wanted = true;                        // a window was told to wait for it since the last DropUnused
};
SRWLOCK g_paintLock = SRWLOCK_INIT;            // guards the two below
std::vector<Painting> g_paintings;
bool g_painterRuns = false;
HWND g_paintNotify = nullptr;                  // set once, before the first painting
UINT g_paintMsg = 0;

bool SameClouds(const Params& a, const Params& b) {   // everything PaintClouds looks at
    return a.width == b.width && a.height == b.height && a.density == b.density && a.opacity == b.opacity &&
           a.color == b.color && a.seed == b.seed;
}

Painting* FindPainting(const Params& p) {      // under g_paintLock
    for (Painting& g : g_paintings) if (SameClouds(g.p, p)) return &g;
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

        auto scene = PaintClouds(p, true);
        AcquireSRWLockExclusive(&g_paintLock);
        Painting* g = FindPainting(p);         // (gone if nobody wants it any more)
        if (g) g->scene = std::move(scene);
        ReleaseSRWLockExclusive(&g_paintLock);
        if (g) PostMessageW(g_paintNotify, g_paintMsg, 0, 0);
    }
}

// The clouds painted for p, or painted now.
std::shared_ptr<const CloudScene> CloudsReady(const Params& p) {
    std::shared_ptr<const CloudScene> scene;
    AcquireSRWLockShared(&g_paintLock);
    if (const Painting* g = FindPainting(p)) scene = g->scene;
    ReleaseSRWLockShared(&g_paintLock);
    return scene ? scene : PaintClouds(p, false);
}

bool BuildClouds(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes) {
    const double k = p.dpi / 96.0;
    const auto scene = CloudsReady(p);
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
            ComPtr<IDCompositionVisual> cv, v;
            ComPtr<IDCompositionScaleTransform> st, ls;
            if (FAILED(dcomp->CreateVisual(&cv)) || FAILED(dcomp->CreateScaleTransform(&st)) ||
                FAILED(dcomp->CreateVisual(&v)) || FAILED(dcomp->CreateScaleTransform(&ls)))
                return false;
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
            ls->SetCenterX(0.f); ls->SetCenterY(0.f);
            ls->SetScaleX((float)(1 / q)); ls->SetScaleY((float)(1 / q));
            v->SetContent(surface.Get());
            v->SetTransform(ls.Get());
            v->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
            v->SetOffsetX((float)(cx + pic.x));
            v->SetOffsetY((float)pic.y);
            if (FAILED(cv->AddVisual(v.Get(), TRUE, nullptr))) return false;
            keep.push_back(v); keep.push_back(ls);
            visuals += 2;
            ++copies;
        }
    }
    bytes += cloudBytes;
    Log(L"weatherfx: clouds: %zu clouds, %d copies, %d visuals, %.1f MB painted in %.0f ms, drift %.0f DIP/s over %.0f s",
        clouds.size(), copies, visuals, cloudBytes / 1048576.0, scene->ms, sign * driftDip, T);
    return true;
}
// ---- Rain: storm clouds above three depth layers of streaks, drawn by RainEngine. ----
// Like rain in photos: long, thin, motion-blurred streaks, many faint far ones that read as a
// haze and a few brighter near ones, all leaning a little with the wind.
struct RainLayer { int tileW, tileH; double speed, length, width, alpha, perMP; };
constexpr RainLayer kRain[] = {   // far .. near; tile heights co-prime-ish so the pattern rarely lines up
    { 520, 509,  900, 40, 1.0, 0.35, 70 },
    { 560, 613, 1300, 62, 1.4, 0.55, 38 },
    { 600, 727, 1800, 92, 1.9, 0.80, 16 },
};
constexpr double kMaxSlant = 25 * kPi / 180;
constexpr double kStillSlant = 4 * kPi / 180;   // a touch of lean even in still air: dead-vertical reads as scratches

// Rain clouds are the cloud colour pushed toward storm: darker on a bright wallpaper (where the
// shapes are already mid-grey), greyer on a dark one (where they are light).
COLORREF StormColor(COLORREF c) {
    const double f = Luminance(c) < 0.6 ? 0.62 : 0.80;
    return RGB((BYTE)(GetRValue(c) * f), (BYTE)(GetGValue(c) * f), (BYTE)(GetBValue(c) * f));
}

// The streaks are drawn by this process, not animated by DWM: three full-screen layers of tiles
// scrolled by DirectComposition cost the compositor a full-screen blend per layer at every refresh
// (240 times a second on a fast display), enough to keep the GPU's memory clock up. Instead one
// small thread draws the streaks of all three layers into one swap chain at half resolution, 60
// times a second, and the compositor only enlarges it. Each distinct streak is drawn once into an
// atlas; a frame is one sprite batch of the streaks in view (a few hundred small rectangles), so
// the software device never touches the empty pixels between them. Positions follow the clock,
// not a frame count, so the fall keeps its speed when a frame is late.
constexpr double kRainScale = 0.5;   // swap chain px per screen px; the compositor enlarges it (linear)
constexpr double kRainHz = 60;
constexpr DWORD kRainStopMs = 100;     // the most the UI thread waits for the drawing thread to end
constexpr UINT32 kAtlasW = 1024;

std::vector<class RainEngine*> g_rainEngines;   // UI thread only: SetPaused finds them by window

// The thread keeps the engine alive for as long as it runs: a call into a hung graphics driver may not
// return for many seconds, and whatever it then touches must still be there.
class RainEngine final : public std::enable_shared_from_this<RainEngine> {
public:
    // One streak of a tile: its sprite in the atlas, and where the sprite's top-left sits relative
    // to the tile's origin (swap chain px).
    struct Streak { D2D1_RECT_U src; float x, y; };
    struct Layer { double tileW, tileH, vx, vy; std::vector<Streak> streaks; };   // swap chain px, px/s

    explicit RainEngine(HWND hwnd) : hwnd_(hwnd) {}
    ~RainEngine() {
        if (thread_) CloseHandle(thread_);   // (this may be running on that thread, as it ends)
        if (timer_) CloseHandle(timer_);
        if (wake_) CloseHandle(wake_);
    }
    RainEngine(const RainEngine&) = delete;
    RainEngine& operator=(const RainEngine&) = delete;

    // Its own D3D device, D2D factory and context: the thread never shares a D3D context or a
    // single-threaded D2D factory with the clock's renderer. Only the swap chain goes to DComp.
    bool Init(int w, int h) {
        bw_ = w; bh_ = h;
        // The GPU when there is one: 60 frames a second in software cost far more CPU than the
        // drawing itself (WARP clears and presents every pixel). WARP if not.
        ComPtr<ID3D11Device> d3d;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                       D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
        hw_ = SUCCEEDED(hr);
        if (!hw_) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                         D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        if (SUCCEEDED(hr)) hr = d3d.As(&dxgi);
        if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
        if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr)) {
            DXGI_SWAP_CHAIN_DESC1 d{};
            d.Width = w; d.Height = h;
            d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            d.SampleDesc.Count = 1;
            d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            d.BufferCount = 2;
            d.Scaling = DXGI_SCALING_STRETCH;
            d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
            hr = factory->CreateSwapChainForComposition(d3d.Get(), &d, nullptr, &swap_);
        }
        D2D1_FACTORY_OPTIONS fo{};
        if (SUCCEEDED(hr)) hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, (void**)d2d_.GetAddressOf());
        ComPtr<ID2D1Device> dev;
        ComPtr<ID2D1DeviceContext> dc;
        if (SUCCEEDED(hr)) hr = d2d_->CreateDevice(dxgi.Get(), &dev);
        if (SUCCEEDED(hr)) hr = dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc);
        if (SUCCEEDED(hr)) hr = dc.As(&dc_);   // (sprite batches: Windows 10 1703 and later)
        if (SUCCEEDED(hr)) hr = dc_->CreateSpriteBatch(&batch_);
        ComPtr<IDXGISurface> back;
        if (SUCCEEDED(hr)) hr = swap_->GetBuffer(0, IID_PPV_ARGS(&back));   // (D3D11 flip model: always the back buffer)
        if (SUCCEEDED(hr)) hr = dc_->CreateBitmapFromDxgiSurface(back.Get(), D2D1::BitmapProperties1(
                                    D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &target_);
        if (SUCCEEDED(hr)) {
            wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            if (!timer_) timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);   // (before Windows 10 1803)
            if (!wake_ || !timer_) hr = E_FAIL;
        }
        if (FAILED(hr)) { Log(L"weatherfx: rain engine setup failed 0x%08X", hr); return false; }
        dc_->SetDpi(96, 96);
        return true;
    }
    ID2D1DeviceContext3* Dc() { return dc_.Get(); }
    IDXGISwapChain1* Swap() { return swap_.Get(); }
    void SetAtlas(ID2D1Bitmap1* atlas, std::vector<Layer>&& layers) { atlas_ = atlas; layers_ = std::move(layers); }

    // Draws the first frame here (so the fade-in has something to show), then hands the device to
    // the thread, which draws from then on, until Stop.
    bool Start() {
        QueryPerformanceFrequency(&freq_);
        QueryPerformanceCounter(&t0_);
        if (!Draw(0)) return false;
        auto self = std::make_unique<std::shared_ptr<RainEngine>>(shared_from_this());   // the thread's own reference
        thread_ = CreateThread(nullptr, 0, [](void* p) -> DWORD {
            const std::unique_ptr<std::shared_ptr<RainEngine>> own(static_cast<std::shared_ptr<RainEngine>*>(p));
            (*own)->Run();
            return 0;
        }, self.get(), 0, nullptr);
        if (!thread_) return false;
        (void)self.release();   // the thread's now
        g_rainEngines.push_back(this);
        return true;
    }
    // Ends the drawing (UI thread). The thread is normally done within a frame. This thread shares input with
    // the desktop, so it doesn't wait for one stuck in the driver: that one frees the engine when it returns.
    void Stop() {
        std::erase(g_rainEngines, this);
        if (!thread_) return;
        stop_ = true;
        SetEvent(wake_);
        if (WaitForSingleObject(thread_, kRainStopMs) != WAIT_OBJECT_0) Log(L"weatherfx: rain thread still busy; leaving it to finish");
    }
    HWND Hwnd() const { return hwnd_; }
    bool Hardware() const { return hw_; }
    void SetPaused(bool paused) {
        if (paused_.exchange(paused) != paused) SetEvent(wake_);
    }

private:
    bool Draw(double t) {
        dest_.clear(); src_.clear();
        for (const Layer& l : layers_) {   // far first, near last
            // The tiles' origin, moved along with the fall and wrapped into [0, tile).
            double ox = std::fmod(l.vx * t, l.tileW), oy = std::fmod(l.vy * t, l.tileH);
            if (ox < 0) ox += l.tileW;
            if (oy < 0) oy += l.tileH;
            const int nx = (int)std::ceil(bw_ / l.tileW) + 1, ny = (int)std::ceil(bh_ / l.tileH) + 1;
            for (int j = -1; j < ny; ++j)
                for (int i = -1; i < nx; ++i) {
                    const float x0 = (float)(ox + i * l.tileW), y0 = (float)(oy + j * l.tileH);
                    for (const Streak& s : l.streaks) {
                        const float x = x0 + s.x, y = y0 + s.y;
                        const float w = float(s.src.right - s.src.left), h = float(s.src.bottom - s.src.top);
                        if (x >= bw_ || y >= bh_ || x + w <= 0 || y + h <= 0) continue;
                        dest_.push_back(D2D1::RectF(x, y, x + w, y + h));
                        src_.push_back(s.src);
                    }
                }
        }
        dc_->SetTarget(target_.Get());
        dc_->BeginDraw();
        dc_->Clear(D2D1::ColorF(0, 0, 0, 0));
        batch_->Clear();
        if (!dest_.empty()) {
            dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);   // (sprite batches require it)
            batch_->AddSprites((UINT32)dest_.size(), dest_.data(), src_.data(), nullptr, nullptr,
                               sizeof(D2D1_RECT_F), sizeof(D2D1_RECT_U), 0, 0);
            dc_->DrawSpriteBatch(batch_.Get(), atlas_.Get(), D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, D2D1_SPRITE_OPTIONS_NONE);
        }
        HRESULT hr = dc_->EndDraw();
        if (SUCCEEDED(hr)) hr = swap_->Present(0, 0);
        if (FAILED(hr)) {
            Log(L"weatherfx: rain frame failed 0x%08X", hr);
            if (hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
                if (!stop_) g_fxLost = true;   // (nobody misses one that was stopped)
            }
            return false;
        }
        return true;
    }

    void Run() {
        const LONGLONG period = freq_.QuadPart / (LONGLONG)kRainHz;   // QPC ticks per frame
        LONGLONG next = t0_.QuadPart + period, busy = 0, since = t0_.QuadPart;
        int frames = 0;
        auto report = [&](const wchar_t* why) {
            LARGE_INTEGER now; QueryPerformanceCounter(&now);
            const double secs = double(now.QuadPart - since) / freq_.QuadPart;
            if (frames) Log(L"weatherfx: rain %s: %d frames in %.1f s (%.1f fps), %.2f ms each", why, frames, secs,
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
    std::atomic<bool> stop_{ false }, paused_{ false };
    int bw_ = 0, bh_ = 0;
    bool hw_ = false;
    ComPtr<IDXGISwapChain1> swap_;
    ComPtr<ID2D1Factory1> d2d_;
    ComPtr<ID2D1DeviceContext3> dc_;
    ComPtr<ID2D1SpriteBatch> batch_;
    ComPtr<ID2D1Bitmap1> target_, atlas_;
    std::vector<Layer> layers_;
    std::vector<D2D1_RECT_F> dest_;   // (kept between frames: no allocation per frame)
    std::vector<D2D1_RECT_U> src_;
    HANDLE thread_ = nullptr, wake_ = nullptr, timer_ = nullptr;
    LARGE_INTEGER freq_{}, t0_{};
};

// The layer's hold on its engine, as a COM object to fit in Keep: releasing it stops the drawing.
class RainHold final : public IUnknown {
public:
    explicit RainHold(std::shared_ptr<RainEngine> engine) : engine_(std::move(engine)) {}
    ~RainHold() { engine_->Stop(); }
    RainHold(const RainHold&) = delete;
    RainHold& operator=(const RainHold&) = delete;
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
    std::shared_ptr<RainEngine> engine_;
};

bool BuildRain(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes, HWND hwnd) {
    const double k = p.dpi / 96.0, gain = p.opacity / 0.4;
    // Everything is drawn at r swap chain px per DIP; the old tiles' streak count per DIP is kept
    // (they were drawn at ts <= 125 %, so their count per tile followed ts, not the monitor's scale).
    const double r = k * kRainScale, ts = std::min(k, 1.25);
    const int bw = std::max(16, (int)std::ceil(p.width * kRainScale)), bh = std::max(16, (int)std::ceil(p.height * kRainScale));
    // Freezing rain and sleet: slower, shorter, chunkier drops with an icy tint.
    const double speedK = p.icy ? 0.62 : 1, lengthK = p.icy ? 0.45 : 1, widthK = p.icy ? 1.7 : 1;
    const COLORREF ice = Luminance(p.color) < 0.6 ? RGB(0x3C, 0x5F, 0x82) : RGB(0xC8, 0xE6, 0xFF);
    auto mix = [](BYTE a, BYTE b, double t) { return (BYTE)std::lround(a + (b - a) * t); };
    const COLORREF col = p.icy ? RGB(mix(GetRValue(p.color), GetRValue(ice), 0.45), mix(GetGValue(p.color), GetGValue(ice), 0.45),
                                     mix(GetBValue(p.color), GetBValue(ice), 0.45))
                               : p.color;

    const auto engine = std::make_shared<RainEngine>(hwnd);
    ComPtr<IUnknown> hold;
    hold.Attach(new RainHold(engine));
    if (!engine->Init(bw, bh)) return false;
    ID2D1DeviceContext3* dc = engine->Dc();

    // The streaks of each layer's tile, as before: head at (x, y), tail back up the direction of
    // travel. Each gets a cell in the atlas (shelf-packed), its own length, width and opacity.
    struct Draft { double hx, hy, tx, ty, w, opacity; int layer; float alpha; double dirX, dirY; };
    std::vector<Draft> drafts;
    std::vector<RainEngine::Layer> layers;
    Rng rng(p.seed);
    int total = 0;
    for (const RainLayer& L0 : kRain) {
        RainLayer L = L0;
        L.speed *= speedK; L.length *= lengthK; L.width *= widthK;
        const double W = std::max(16.0, std::round(L.tileW * r)), H = std::max(16.0, std::round(L.tileH * r));
        const double vy = L.speed * r;   // swap chain px/s
        // Streaks lean along their velocity; a strong wind is capped so rain never goes sideways.
        const double still = p.windVx < 0 ? -kStillSlant : kStillSlant;
        const double ang = std::clamp(std::atan2(p.windVx * k, L.speed * k) + still, -kMaxSlant, kMaxSlant);
        const double vx = vy * std::tan(ang), dirX = std::sin(ang), dirY = std::cos(ang);
        const int count = (int)std::lround(p.density * (L.tileW * ts * L.tileH * ts / 1e6) * L.perMP);
        for (int i = 0; i < count; ++i) {
            const double x = rng.Range(0, W), y = rng.Range(0, H);
            const double len = L.length * r * rng.Range(0.6, 1.4), w = L.width * r * rng.Range(0.85, 1.15);
            const double opacity = rng.Range(0.45, 1.0);
            drafts.push_back({ x, y, x - dirX * len, y - dirY * len, w, opacity, (int)layers.size(),
                               (float)std::min(L.alpha * gain, 1.0), dirX, dirY });
        }
        layers.push_back({ W, H, vx, vy, {} });
        total += count;
        Log(L"weatherfx: rain layer %.0fx%.0f px, %d streaks, %.0f px/s, slant %.1f deg", W, H, count, vy / kRainScale, ang * 180 / kPi);
    }

    // Shelf packing: cells left to right, a new row when one is full.
    struct Cell { UINT32 x, y, w, h; float ox, oy; };   // ox, oy: the cell's top-left relative to the streak's head
    std::vector<Cell> cells;
    UINT32 cx = 0, cy = 0, rowH = 0;
    for (const Draft& d : drafts) {
        const double pad = d.w / 2 + 1.5;
        const double x0 = std::min(d.hx, d.tx) - pad, y0 = std::min(d.hy, d.ty) - pad;
        const UINT32 w = (UINT32)std::ceil(std::max(d.hx, d.tx) + pad - x0), h = (UINT32)std::ceil(std::max(d.hy, d.ty) + pad - y0);
        if (cx + w > kAtlasW) { cx = 0; cy += rowH; rowH = 0; }
        cells.push_back({ cx, cy, w, h, (float)(x0 - d.hx), (float)(y0 - d.hy) });
        cx += w; rowH = std::max(rowH, h);
    }
    const UINT32 atlasH = std::max<UINT32>(1, cy + rowH);

    ComPtr<ID2D1Bitmap1> atlas;
    ComPtr<ID2D1Factory> factory;
    dc->GetFactory(&factory);
    ComPtr<ID2D1StrokeStyle> caps;
    HRESULT hr = dc->CreateBitmap(D2D1::SizeU(kAtlasW, atlasH), nullptr, 0, D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                                  D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), &atlas);
    if (SUCCEEDED(hr)) hr = factory->CreateStrokeStyle(
        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, &caps);
    if (FAILED(hr)) { Log(L"weatherfx: rain: atlas setup failed 0x%08X", hr); return false; }
    dc->SetTarget(atlas.Get());
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    for (size_t i = 0; i < drafts.size() && SUCCEEDED(hr); ++i) {
        const Draft& d = drafts[i];
        const Cell& c = cells[i];
        // The cell, clipped so a stroke never bleeds into its neighbours.
        const float hx = c.x - c.ox, hy = c.y - c.oy;   // the head inside the atlas
        const D2D1_POINT_2F head = D2D1::Point2F(hx, hy), tail = D2D1::Point2F((float)(hx + d.tx - d.hx), (float)(hy + d.ty - d.hy));
        const D2D1_GRADIENT_STOP gs[2] = { { 0.f, Color(col, 0.f) }, { 1.f, Color(col, d.alpha) } };
        ComPtr<ID2D1GradientStopCollection> stops;
        ComPtr<ID2D1LinearGradientBrush> brush;
        hr = dc->CreateGradientStopCollection(gs, 2, &stops);
        if (SUCCEEDED(hr)) hr = dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(tail, head), stops.Get(), &brush);
        if (SUCCEEDED(hr)) {
            brush->SetOpacity((float)d.opacity);
            dc->PushAxisAlignedClip(D2D1::RectF((float)c.x, (float)c.y, (float)(c.x + c.w), (float)(c.y + c.h)), D2D1_ANTIALIAS_MODE_ALIASED);
            dc->DrawLine(tail, head, brush.Get(), (float)d.w, caps.Get());
            dc->PopAxisAlignedClip();
        }
        layers[d.layer].streaks.push_back({ D2D1::RectU(c.x, c.y, c.x + c.w, c.y + c.h), (float)d.hx + c.ox, (float)d.hy + c.oy });
    }
    const HRESULT end = dc->EndDraw();
    dc->SetTarget(nullptr);
    if (FAILED(hr) || FAILED(end)) { Log(L"weatherfx: rain: atlas drawing failed 0x%08X", FAILED(hr) ? hr : end); return false; }
    engine->SetAtlas(atlas.Get(), std::move(layers));
    bytes += size_t(kAtlasW) * atlasH * 4 + size_t(bw) * bh * 4 * 2;

    // One visual shows the swap chain, enlarged to the monitor.
    ComPtr<IDCompositionVisual> v;
    ComPtr<IDCompositionScaleTransform> st;
    if (FAILED(dcomp->CreateVisual(&v)) || FAILED(dcomp->CreateScaleTransform(&st))) return false;
    st->SetScaleX((float)(double(p.width) / bw)); st->SetScaleY((float)(double(p.height) / bh));
    v->SetTransform(st.Get());
    v->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
    if (FAILED(v->SetContent(engine->Swap())) || FAILED(layer->AddVisual(v.Get(), TRUE, nullptr))) return false;
    if (!engine->Start()) return false;
    keep.push_back(v); keep.push_back(st); keep.push_back(hold);
    Log(L"weatherfx: rain: %d streaks in 3 layers, atlas %ux%u, drawn at %dx%d, %.0f Hz on the %s", total, kAtlasW, atlasH, bw, bh,
        kRainHz, engine->Hardware() ? L"GPU" : L"CPU (WARP)");
    return true;
}

// ---- Fog: a pale veil over everything, thicker mist low down, drifting slowly. ----
// Fog hides the distance rather than filling the sky: a faint even veil, then two layers of mist
// over the lower part of the screen (where the land would be), denser toward the bottom. Each is
// one picture as wide as its loop (clouds.cpp paints it); the near one drifts faster, so the mist
// keeps changing shape.
constexpr double kFogScale = 0.25;   // picture px per screen px: mist has no fine detail

bool BuildFog(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes) {
    const double W = p.width, H = p.height, k = p.dpi / 96.0, gain = p.opacity / 0.4;
    // Fog lightens: the shape colour pulled toward white, mid-grey (a bright wallpaper) further.
    const bool grey = Luminance(p.color) < 0.6;
    auto pale = [&](BYTE v) { return (BYTE)std::lround(v + (255 - v) * (grey ? 0.65 : 0.5)); };
    const COLORREF col = RGB(pale(GetRValue(p.color)), pale(GetGValue(p.color)), pale(GetBValue(p.color)));
    const double dens = std::clamp((double)p.density, 0.5, 1.6);

    // The veil: a tiny solid surface stretched over the monitor.
    auto veilS = NewSurface(dcomp, 8, 8);
    if (!veilS) return false;
    {
        ComPtr<ID2D1DeviceContext> dc;
        if (!Begin(veilS.Get(), 8, 8, dc)) return false;
        dc->Clear(Color(col, (float)std::min((grey ? 0.07 : 0.04) * gain * dens, 0.4)));
        if (!End(veilS.Get(), dc.Get())) return false;
    }
    keep.push_back(veilS);
    bytes += 8 * 8 * 4;
    ComPtr<IDCompositionVisual> veil;
    ComPtr<IDCompositionScaleTransform> vs;
    if (FAILED(dcomp->CreateVisual(&veil)) || FAILED(dcomp->CreateScaleTransform(&vs))) return false;
    vs->SetScaleX((float)(W / 8)); vs->SetScaleY((float)(H / 8));
    veil->SetContent(veilS.Get());
    veil->SetTransform(vs.Get());
    if (FAILED(layer->AddVisual(veil.Get(), TRUE, nullptr))) return false;
    keep.push_back(veil); keep.push_back(vs);

    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&t0);
    Rng rng(p.seed ^ 0xF06u);
    const CloudPainter painter;
    struct Mist { double period, height, speed, alpha; };   // of the screen's width, of its height, DIPs/s, opacity
    const double drift = std::clamp(std::abs(p.windVx) * 0.1, 4.0, 25.0), sign = p.windVx < 0 ? -1 : 1;
    const Mist kMist[] = { { 1.5, 0.52, drift * 0.6, grey ? 0.34 : 0.15 }, { 1.2, 0.36, drift, grey ? 0.46 : 0.17 } };   // far, near
    IDCompositionVisual* below = veil.Get();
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
    Log(L"weatherfx: fog: veil + 2 layers of mist, drawn in %.0f ms, drift %.0f DIP/s", 1000.0 * (t1.QuadPart - t0.QuadPart) / f.QuadPart,
        sign * drift);
    return true;
}
// ---- Lightning: a soft glow in the sky behind the clouds, now and then. ----
// Not a full-screen flash (harsh to work next to, and photosensitivity guidance allows at most
// three flashes a second): one gentle pulse, 80 ms up and ~450 ms down, at most once every
// 6 s, somewhere along the top, lighting the clouds from behind. The whole schedule is baked
// into one long repeating animation, so lightning costs no wake-ups either.
constexpr int kGlow = 256;
constexpr double kStormPeriod = 97;   // s; prime-ish, so it doesn't line up with the cloud drift

bool BuildLightning(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes) {
    auto glow = NewSurface(dcomp, kGlow, kGlow);
    if (!glow) return false;
    {
        ComPtr<ID2D1DeviceContext> dc;
        if (!Begin(glow.Get(), kGlow, kGlow, dc)) return false;
        // Brightest at the top centre, fading out downwards and sideways; a cool white whatever
        // the wallpaper, since lightning lights things up.
        const D2D1_COLOR_F c = D2D1::ColorF(0.92f, 0.94f, 1.0f, 1.f), c0 = D2D1::ColorF(0.92f, 0.94f, 1.0f, 0.f);
        const D2D1_GRADIENT_STOP gs[3] = { { 0.f, c }, { 0.4f, D2D1::ColorF(c.r, c.g, c.b, 0.45f) }, { 1.f, c0 } };
        ComPtr<ID2D1GradientStopCollection> stops;
        ComPtr<ID2D1RadialGradientBrush> brush;
        if (SUCCEEDED(dc->CreateGradientStopCollection(gs, 3, &stops)) &&
            SUCCEEDED(dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(kGlow / 2.f, 0), {}, kGlow / 2.f, (float)kGlow), stops.Get(), &brush)))
            dc->FillRectangle(D2D1::RectF(0, 0, (float)kGlow, (float)kGlow), brush.Get());
        if (!End(glow.Get(), dc.Get()) || !brush) return false;
    }
    keep.push_back(glow);
    bytes += size_t(kGlow) * kGlow * 4;

    // On a bright wallpaper the glow lies over dark storm clouds and has a pale sky around it, so
    // it needs more strength to read as a flash.
    const double W = p.width, H = p.height, gain = p.opacity / 0.4 * (Luminance(p.color) < 0.6 ? 2.2 : 1.0);
    Rng rng(p.seed ^ 0x7C3Fu);
    std::vector<Seg> op, xs;
    double t = rng.Range(3, 9), last = 0, lastX = 0;
    int flashes = 0;
    while (t < kStormPeriod - 1.5) {
        const double peak = std::min(rng.Range(0.16, 0.28) * gain, 0.6), up = 0.08, down = rng.Range(0.35, 0.55);
        const double x = rng.Range(0.1, 0.9) * W;
        op.push_back({ last, t - last, { 0, 0, 0, 0 } });                       // dark
        op.push_back({ t, up, { 0, peak / up, 0, 0 } });                       // rise
        op.push_back({ t + up, down, { peak, -2 * peak / down, peak / (down * down), 0 } });   // ease out to 0
        xs.push_back({ lastX, t + up + down - lastX, { x - W * 0.6, 0, 0, 0 } });   // moved while dark
        last = lastX = t + up + down;
        t = last + rng.Range(6, 20);
        ++flashes;
    }
    op.push_back({ last, kStormPeriod - last, { 0, 0, 0, 0 } });
    xs.push_back({ lastX, kStormPeriod - lastX, { xs.empty() ? 0 : xs.back().c[0], 0, 0, 0 } });

    ComPtr<IDCompositionVisual> v;
    ComPtr<IDCompositionScaleTransform> st;
    ComPtr<IDCompositionEffectGroup> fx;
    if (FAILED(dcomp->CreateVisual(&v)) || FAILED(dcomp->CreateScaleTransform(&st)) || FAILED(dcomp->CreateEffectGroup(&fx)))
        return false;
    auto opacity = Loop(dcomp, op, kStormPeriod, 0), offX = Loop(dcomp, xs, kStormPeriod, 0);
    if (!opacity || !offX) return false;
    st->SetScaleX((float)(W * 1.2 / kGlow));
    st->SetScaleY((float)(H * 0.75 / kGlow));
    v->SetContent(glow.Get());
    v->SetTransform(st.Get());
    fx->SetOpacity(opacity.Get());
    v->SetEffect(fx.Get());
    v->SetOffsetX(offX.Get());
    if (FAILED(layer->AddVisual(v.Get(), TRUE, nullptr))) return false;
    keep.push_back(v); keep.push_back(st); keep.push_back(fx); keep.push_back(opacity); keep.push_back(offX);
    Log(L"weatherfx: lightning: %d flashes per %.0f s", flashes, kStormPeriod);
    return true;
}

// ---- Snow: soft flakes in three depth layers, drifting down and swaying. ----
// Snow falls slowly and wanders: near flakes are bigger, faster and sway wider than far ones.
// Flakes stay clear of the tile's left and right edges, so each column of tiles can sway on
// its own phase (no flake is cut between two columns) and the layer never moves in lockstep.
struct SnowLayer { int tileW, tileH; double speed, rMin, rMax, alpha, perMP, sway, swayPeriod; };
constexpr SnowLayer kSnow[] = {   // far .. near
    { 500, 509, 32, 2.2, 3.4, 0.55, 140, 10, 6.5 },
    { 540, 613, 50, 3.6, 5.4, 0.75,  68, 16, 5.0 },
    { 580, 727, 78, 5.6, 8.8, 0.95,  26, 24, 3.8 },
};
// Sleet's ice pellets: small, hard and fast, barely swaying; sparse among the short streaks.
constexpr SnowLayer kPellets[] = {
    { 500, 509, 210, 1.5, 2.2, 0.75, 80, 2, 2.5 },
    { 540, 613, 300, 2.1, 3.0, 0.90, 45, 3, 2.1 },
    { 580, 727, 420, 2.8, 4.0, 1.00, 20, 4, 1.7 },
};

bool BuildSnow(IDCompositionDevice* dcomp, IDCompositionVisual* layer, Keep& keep, const Params& p, size_t& bytes,
               bool pellets = false) {
    const double k = p.dpi / 96.0, gain = p.opacity / 0.4;
    const double ts = std::min(k, 1.25), f = k / ts;   // as rain: tiles at <= 125 %, enlarged on screen
    Rng rng(p.seed ^ (pellets ? 0x1CEu : 0x5A0Bu));
    IDCompositionVisual* belowLayer = nullptr;
    int total = 0;
    for (const SnowLayer& L : pellets ? kPellets : kSnow) {
        const int W = std::max(16, (int)std::lround(L.tileW * ts)), H = std::max(16, (int)std::lround(L.tileH * ts));
        const double Ws = W * f, Hs = H * f;
        const double vy = L.speed * k;
        // Snow is light: the wind carries it further sideways than rain, slower layers lean more.
        const double vx = std::clamp(p.windVx * k * 0.5, -vy * 1.2, vy * 1.2);
        const int count = (int)std::lround(p.density * (double(W) * H / 1e6) * L.perMP);
        const double margin = L.rMax * ts + 1;

        auto tile = NewSurface(dcomp, W, H);
        if (!tile) return false;
        {
            ComPtr<ID2D1DeviceContext> dc;
            if (!Begin(tile.Get(), W, H, dc)) return false;
            const float a = (float)std::min(L.alpha * gain, 1.0);
            // Pellets are ice: a harder edge than a flake.
            const D2D1_GRADIENT_STOP gs[3] = { { 0.f, Color(p.color, a) }, { pellets ? 0.7f : 0.45f, Color(p.color, a * 0.85f) },
                                               { 1.f, Color(p.color, 0.f) } };
            ComPtr<ID2D1GradientStopCollection> stops;
            ComPtr<ID2D1RadialGradientBrush> brush;
            HRESULT hr = dc->CreateGradientStopCollection(gs, 3, &stops);
            if (SUCCEEDED(hr)) hr = dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({}, {}, 1, 1),
                                                                  stops.Get(), &brush);
            if (SUCCEEDED(hr)) {
                for (int i = 0; i < count; ++i) {
                    const double x = rng.Range(margin, W - margin), y = rng.Range(0, H);
                    const float r = (float)(rng.Range(L.rMin, L.rMax) * ts);
                    brush->SetOpacity((float)rng.Range(0.55, 1.0));
                    brush->SetRadiusX(r); brush->SetRadiusY(r);
                    // Wrapped vertically only: the tile scrolls down; sideways it never wraps.
                    for (int oy = -1; oy <= 1; ++oy) {
                        const D2D1_POINT_2F c = D2D1::Point2F((float)x, (float)(y + oy * H));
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
            keep.push_back(col); keep.push_back(sx);
            IDCompositionVisual* below = nullptr;
            for (int j = 0; j < rows; ++j) {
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

// The clouds of the effect p (after AtNight): its own, or the cover its rain or snow falls from.
Params CloudsFor(Params p) {
    if (p.kind == Kind::Rain || p.kind == Kind::Snow) {
        p.density = (float)std::clamp(0.9 + 0.5 * p.density, 1.0, 1.6);   // light: broken; heavy: overcast
        if (p.kind == Kind::Rain) p.color = StormColor(p.color);
    }
    return p;
}

}   // namespace

std::wstring Describe(const Params& p) {
    static const wchar_t* kNames[] = { L"none", L"clouds", L"rain", L"snow", L"fog" };
    const int kind = std::clamp((int)p.kind, 0, 4);
    wchar_t buf[160];
    swprintf_s(buf, L"%s%s%s %dx%d@%ddpi #%02X%02X%02X a%d w%d d%d s%u", kNames[kind],
               p.icy ? L"+icy" : L"", p.lightning ? L"+lightning" : L"", p.width, p.height,
               (int)std::lround(p.dpi), GetRValue(p.color), GetGValue(p.color), GetBValue(p.color),
               (int)std::lround(p.opacity * 100), (int)std::lround(p.windVx), (int)std::lround(p.density * 100), p.seed);
    return buf;
}

void PaintInBackground(HWND notify, UINT msg) {
    g_paintNotify = notify;
    g_paintMsg = msg;
}

bool Ready(const Params& day) {
    if (!g_paintNotify || day.width <= 0 || day.height <= 0 ||
        (day.kind != Kind::Clouds && day.kind != Kind::Rain && day.kind != Kind::Snow)) return true;
    const Params p = CloudsFor(AtNight(day));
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
    if (p.kind == Kind::Clouds) {
        ok = BuildClouds(dcomp, layer, *keep, CloudsFor(p), bytes);
    } else if (p.kind == Kind::Fog) {
        ok = BuildFog(dcomp, layer, *keep, p, bytes);
    } else {
        // Rain and snow fall from a cloud cover: the particles in one container, the clouds in a
        // second one explicitly above it (so they hide where the particles start).
        ComPtr<IDCompositionVisual> fall, sky;
        ok = SUCCEEDED(dcomp->CreateVisual(&fall)) && SUCCEEDED(dcomp->CreateVisual(&sky)) &&
             SUCCEEDED(layer->AddVisual(fall.Get(), TRUE, nullptr)) &&
             SUCCEEDED(layer->AddVisual(sky.Get(), TRUE, fall.Get()));
        if (ok) {
            keep->push_back(fall); keep->push_back(sky);
            Params particles = p;
            const Params clouds = CloudsFor(p);
            if (p.kind == Kind::Rain) {
                // On a bright wallpaper mid-grey streaks would vanish: they take the storm tone too.
                if (Luminance(p.color) < 0.6) particles.color = clouds.color;
                ok = BuildRain(dcomp, fall.Get(), *keep, particles, bytes, hwnd);
                if (ok && p.icy) {   // sleet: ice pellets among the drops, in their own container
                    ComPtr<IDCompositionVisual> ice;
                    Params pel = particles;
                    // Bright ice on a dark wallpaper; on a bright one the icy streak tone carries it.
                    if (Luminance(p.color) >= 0.6) pel.color = RGB(0xF4, 0xFA, 0xFF);
                    ok = SUCCEEDED(dcomp->CreateVisual(&ice)) && SUCCEEDED(layer->AddVisual(ice.Get(), TRUE, fall.Get())) &&
                         BuildSnow(dcomp, ice.Get(), *keep, pel, bytes, true);
                    if (ice) keep->push_back(ice);
                }
                if (ok && p.lightning) {
                    // On a dark wallpaper, between the rain and the clouds: it lights them from behind.
                    // On a bright one a pale glow behind them vanishes into the sky, so it goes over
                    // the dark storm clouds instead and lights them up.
                    IDCompositionVisual* below = Luminance(p.color) < 0.6 ? sky.Get() : fall.Get();
                    ComPtr<IDCompositionVisual> storm;
                    ok = SUCCEEDED(dcomp->CreateVisual(&storm)) && SUCCEEDED(layer->AddVisual(storm.Get(), TRUE, below)) &&
                         BuildLightning(dcomp, storm.Get(), *keep, p, bytes);
                    if (storm) keep->push_back(storm);
                }
            } else {
                // Snow clouds keep the plain cloud tone, and the flakes the shape colour: light on
                // a dark wallpaper, mid-grey on a bright one (where white flakes would vanish).
                ok = BuildSnow(dcomp, fall.Get(), *keep, particles, bytes);
            }
            ok = ok && BuildClouds(dcomp, sky.Get(), *keep, clouds, bytes);
        }
    }
    if (ok && fadeSeconds > 0) {
        // One effect group on the container fades the whole scene in (nested groups multiply).
        ComPtr<IDCompositionEffectGroup> fx;
        auto fade = Fade(dcomp, fadeSeconds, 0.f, 1.f);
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
    for (RainEngine* e : g_rainEngines)
        if (e->Hwnd() == hwnd) e->SetPaused(paused);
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
