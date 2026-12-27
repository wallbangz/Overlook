// Wallpaper lightness sampling for auto-contrast.
//
// Resolves the wallpaper shown on a monitor through IDesktopWallpaper, decodes a small
// (<= 512 px) copy with WIC, and maps the clock's screen region into image space using
// the wallpaper position mode. The decoded copy is cached until the wallpaper changes.
#include "wallpaper.h"
#include "settings.h"

#include <shobjidl.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <memory>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

struct ResolvedWallpaper {
    std::wstring path;                  // empty = solid colour only
    DESKTOP_WALLPAPER_POSITION pos = DWPOS_FILL;
    COLORREF bg = RGB(0, 0, 0);
    RECT monitor{};                     // monitor rect as IDesktopWallpaper reports it
    RECT virtualRect{};                 // union of all wallpaper monitors (for span / tile)
    FILETIME mtime{};
    ULONGLONG size = 0;
    const wchar_t* source = L"none";
};

// A decoded (downscaled) copy of one file, as it was at one stamp.
struct Image {
    std::wstring path;
    FILETIME mtime{};
    ULONGLONG size = 0;
    bool ok = false;                    // false: it couldn't be decoded (sampled as the background colour)
    UINT origW = 0, origH = 0;          // full image size
    UINT w = 0, h = 0;                  // decoded (downscaled) size
    std::vector<uint32_t> px;           // 32bppBGR, w*h
    int failures = 0;                   // decodes of the file at this stamp that failed, and when the last did
    ULONGLONG failedAt = 0;
};
using ImagePtr = std::shared_ptr<const Image>;

// What Resolve said for one monitor (keyed by the rect it was asked for), and when.
struct Resolved { RECT rect{}; ResolvedWallpaper rw; ULONGLONG at = 0; };
constexpr ULONGLONG kResolveMaxAgeMs = 5 * 60 * 1000;

// Shared by the clock's thread and the wallpaper worker (StartWallpaperWorker); g_lock guards both.
// The slow parts (asking Explorer, decoding) happen outside it.
SRWLOCK g_lock = SRWLOCK_INIT;
std::vector<ImagePtr> g_images;       // decoded files: one per file, shared by the monitors that show it
std::vector<Resolved> g_resolved;     // what each monitor shows
std::vector<RECT> g_waited;           // monitors WaitForWallpaper has had its one wait for
std::vector<RECT> g_noAnswer;         // monitors the worker asked about and got no answer for
bool g_async = false;                 // a worker gathers all this; samples never ask Explorer or decode

struct Shared {   // AcquireSRWLockShared for the scope
    Shared() { AcquireSRWLockShared(&g_lock); }
    ~Shared() { ReleaseSRWLockShared(&g_lock); }
};
struct Exclusive {
    Exclusive() { AcquireSRWLockExclusive(&g_lock); }
    ~Exclusive() { ReleaseSRWLockExclusive(&g_lock); }
};

bool SameRect(const RECT& a, const RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

LONGLONG Overlap(const RECT& a, const RECT& b) {
    RECT r;
    if (!IntersectRect(&r, &a, &b)) return 0;
    return (LONGLONG)(r.right - r.left) * (r.bottom - r.top);
}

bool HasRect(const std::vector<RECT>& v, const RECT& r) {
    return std::any_of(v.begin(), v.end(), [&](const RECT& x) { return SameRect(x, r); });
}

bool FileInfo(const std::wstring& path, FILETIME& mtime, ULONGLONG& size) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return false;
    if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    mtime = fa.ftLastWriteTime;
    size = (ULONGLONG(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
    return size > 0;
}

std::wstring ThemesDir() {
    PWSTR appdata = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appdata))) {
        dir = std::wstring(appdata) + L"\\Microsoft\\Windows\\Themes\\";
    }
    CoTaskMemFree(appdata);
    return dir;
}

bool Resolve(const RECT& monitorRect, ResolvedWallpaper& out) {
    ComPtr<IDesktopWallpaper> dw;
    // Fresh instance per call: a cached proxy would die with Explorer.
    HRESULT hr = CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&dw));
    if (FAILED(hr)) {
        Log(L"wallpaper: IDesktopWallpaper unavailable (0x%08X)", (unsigned)hr);
        return false;
    }

    UINT count = 0;
    dw->GetMonitorDevicePathCount(&count);

    int best = -1;
    LONGLONG bestOverlap = 0;
    bool exact = false;
    std::wstring bestId;
    RECT bestRect{};
    RECT virt{};
    bool haveVirt = false;

    for (UINT i = 0; i < count; ++i) {
        LPWSTR id = nullptr;
        if (FAILED(dw->GetMonitorDevicePathAt(i, &id)) || !id) continue;
        RECT r{};
        if (dw->GetMonitorRECT(id, &r) == S_OK) {
            if (!haveVirt) { virt = r; haveVirt = true; }
            else UnionRect(&virt, &virt, &r);
            if (!exact) {
                if (SameRect(r, monitorRect)) {
                    exact = true; best = (int)i; bestId = id; bestRect = r;
                } else {
                    LONGLONG ov = Overlap(r, monitorRect);
                    if (ov > bestOverlap) { bestOverlap = ov; best = (int)i; bestId = id; bestRect = r; }
                }
            }
        }
        CoTaskMemFree(id);
    }
    if (best < 0) {
        Log(L"wallpaper: no IDesktopWallpaper monitor matches the target (%u monitors)", count);
        return false;
    }

    out.monitor = bestRect;
    out.virtualRect = virt;
    dw->GetPosition(&out.pos);
    dw->GetBackgroundColor(&out.bg);

    LPWSTR wp = nullptr;
    if (SUCCEEDED(dw->GetWallpaper(bestId.c_str(), &wp)) && wp) {
        out.path = wp;
    }
    CoTaskMemFree(wp);

    if (FileInfo(out.path, out.mtime, out.size)) {
        out.source = L"IDesktopWallpaper";
        return true;
    }

    // Personalize > Background set to "Solid color": the transcoded copies below are left over from
    // the last picture, so sampling them would judge the text against an image that isn't shown.
    // (BackgroundType 0 picture, 1 solid colour, 2 slideshow, 3 Spotlight; absent on older builds.)
    DWORD type = 0, typeSize = sizeof(type);
    if (out.path.empty() &&
        RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Wallpapers",
                     L"BackgroundType", RRF_RT_REG_DWORD, nullptr, &type, &typeSize) == ERROR_SUCCESS && type == 1) {
        out.source = L"solid colour";
        return true;
    }

    // Fallbacks: Explorer's per-monitor transcoded copies, then the shared one.
    std::wstring themes = ThemesDir();
    if (!themes.empty()) {
        wchar_t name[32];
        swprintf_s(name, L"Transcoded_%03d", best);
        std::wstring p = themes + name;
        if (FileInfo(p, out.mtime, out.size)) {
            out.path = p; out.source = L"Transcoded_NNN";
            return true;
        }
        p = themes + L"TranscodedWallpaper";
        if (FileInfo(p, out.mtime, out.size)) {
            out.path = p; out.source = L"TranscodedWallpaper";
            return true;
        }
    }

    out.path.clear();
    out.source = L"solid colour";
    return true;
}

bool Decode(IWICImagingFactory* wic, const std::wstring& path, Image& c) {
    ComPtr<IWICBitmapDecoder> dec;
    HRESULT hr = wic->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec);
    if (FAILED(hr)) {
        Log(L"wallpaper: cannot decode %s (0x%08X)", PrivatePath(path, L"wallpaper").c_str(), (unsigned)hr);
        return false;
    }

    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(dec->GetFrame(0, &frame))) return false;

    UINT iw = 0, ih = 0;
    if (FAILED(frame->GetSize(&iw, &ih)) || !iw || !ih) return false;

    const UINT kMax = 512;
    UINT w = iw, h = ih;
    if (iw >= ih && iw > kMax) { w = kMax; h = (UINT)((double)ih * kMax / iw + 0.5); }
    else if (ih > iw && ih > kMax) { h = kMax; w = (UINT)((double)iw * kMax / ih + 0.5); }
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    ComPtr<IWICBitmapSource> src = frame;
    if (w != iw || h != ih) {
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(wic->CreateBitmapScaler(&scaler))) return false;
        if (FAILED(scaler->Initialize(frame.Get(), w, h, WICBitmapInterpolationModeFant))) return false;
        src = scaler;
    }

    ComPtr<IWICFormatConverter> conv;
    if (FAILED(wic->CreateFormatConverter(&conv))) return false;
    if (FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone,
                                nullptr, 0.0, WICBitmapPaletteTypeCustom))) return false;

    std::vector<uint32_t> px((size_t)w * h);
    if (FAILED(conv->CopyPixels(nullptr, w * 4, (UINT)(px.size() * 4), reinterpret_cast<BYTE*>(px.data()))))
        return false;

    c.origW = iw; c.origH = ih;
    c.w = w; c.h = h;
    c.px.swap(px);
    return true;
}

struct Lut {
    double v[256];
    Lut() { for (int i = 0; i < 256; ++i) v[i] = SrgbToLinear(i / 255.0); }
};
const Lut& LinLut() { static Lut lut; return lut; }

struct Lin { double r, g, b; };   // linear-light sRGB

// k: the screensaver's darkening, sRGB values scaled by k (1 = as is), as a black overlay at 1 - k does.
double SrgbScaled(int v, double k) {
    if (k >= 1) return LinLut().v[v];
    return SrgbToLinear(v / 255.0 * k);
}

Lin LinearBGR(uint32_t bgr, double k) {
    return { SrgbScaled((bgr >> 16) & 0xFF, k), SrgbScaled((bgr >> 8) & 0xFF, k), SrgbScaled(bgr & 0xFF, k) };
}

Lin LinearColorref(COLORREF c, double k) {
    return { SrgbScaled(GetRValue(c), k), SrgbScaled(GetGValue(c), k), SrgbScaled(GetBValue(c), k) };
}

double Wrap(double v, double m) {
    double r = std::fmod(v, m);
    return r < 0 ? r + m : r;
}

// Linear colour of the wallpaper at screen point (sx, sy).
Lin SamplePixel(const Image* img, const ResolvedWallpaper& rw, double sx, double sy, const Lin& bg, double k) {
    if (!img || !img->ok) return bg;
    const Image& c = *img;

    const double iw = c.origW, ih = c.origH;
    const RECT& M = rw.monitor;
    double mw = double(M.right - M.left), mh = double(M.bottom - M.top);
    double rx = sx - M.left, ry = sy - M.top;
    double ix = 0, iy = 0;   // position in full-size image pixels

    switch (rw.pos) {
    case DWPOS_STRETCH:
        ix = rx * iw / mw; iy = ry * ih / mh;
        break;
    case DWPOS_FIT: {
        double s = (std::min)(mw / iw, mh / ih);
        ix = (rx - (mw - iw * s) / 2) / s;
        iy = (ry - (mh - ih * s) / 2) / s;
        break;
    }
    case DWPOS_CENTER:
        ix = rx - (mw - iw) / 2;
        iy = ry - (mh - ih) / 2;
        break;
    case DWPOS_TILE:
        ix = Wrap(sx - rw.virtualRect.left, iw);
        iy = Wrap(sy - rw.virtualRect.top, ih);
        break;
    case DWPOS_SPAN: {
        const RECT& V = rw.virtualRect;
        double vw = double(V.right - V.left), vh = double(V.bottom - V.top);
        double s = (std::max)(vw / iw, vh / ih);
        ix = (sx - V.left - (vw - iw * s) / 2) / s;
        iy = (sy - V.top - (vh - ih * s) / 2) / s;
        break;
    }
    case DWPOS_FILL:
    default: {
        double s = (std::max)(mw / iw, mh / ih);
        ix = (rx - (mw - iw * s) / 2) / s;
        iy = (ry - FillTop(mh, ih * s)) / s;
        break;
    }
    }

    if (ix < 0 || iy < 0 || ix >= iw || iy >= ih) return bg;   // letterbox / outside a centred image
    UINT bx = (UINT)(ix * c.w / iw), by = (UINT)(iy * c.h / ih);
    if (bx >= c.w) bx = c.w - 1;
    if (by >= c.h) by = c.h - 1;
    return LinearBGR(c.px[(size_t)by * c.w + bx], k);
}

const wchar_t* PosName(DESKTOP_WALLPAPER_POSITION p) {
    switch (p) {
    case DWPOS_CENTER: return L"center";
    case DWPOS_TILE: return L"tile";
    case DWPOS_STRETCH: return L"stretch";
    case DWPOS_FIT: return L"fit";
    case DWPOS_FILL: return L"fill";
    case DWPOS_SPAN: return L"span";
    default: return L"?";
    }
}

// The copy of `path` in g_images: at that stamp, or (mtime nullptr) whichever there is. Call under g_lock.
ImagePtr FindImage(const std::wstring& path, const FILETIME* mtime, ULONGLONG size) {
    for (auto& i : g_images)
        if (i->path == path && (!mtime || (i->size == size && CompareFileTime(&i->mtime, mtime) == 0))) return i;
    return nullptr;
}

// Keeps `img` as the copy of its file (replacing one of an older stamp) and drops the files no monitor
// shows any more. Call under the exclusive g_lock.
void StoreImage(const ImagePtr& img) {
    std::erase_if(g_images, [&](const ImagePtr& i) {
        if (i->path == img->path) return true;
        return std::none_of(g_resolved.begin(), g_resolved.end(), [&](const Resolved& r) { return r.rw.path == i->path; });
    });
    g_images.push_back(img);
}

// A picture that couldn't be decoded may only have been locked, or half written: worth a few more tries, a
// little apart, though its stamp is still the same.
bool WorthRetrying(const Image& i) {
    return !i.ok && i.failures < 5 && GetTickCount64() - i.failedAt >= 30 * 1000;
}

// `before`: the failed copy this try replaces.
ImagePtr DecodeFile(IWICImagingFactory* wic, const ResolvedWallpaper& rw, const Image* before = nullptr) {
    auto img = std::make_shared<Image>();
    img->path = rw.path; img->mtime = rw.mtime; img->size = rw.size;
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    img->ok = wic && Decode(wic, rw.path, *img);
    QueryPerformanceCounter(&t1);
    if (!img->ok) { img->failures = before ? before->failures + 1 : 1; img->failedAt = GetTickCount64(); }
    Log(L"wallpaper: %s via %s, %ux%u -> %ux%u, mode=%s, decoded in %.1f ms%s",
        PrivatePath(rw.path, L"wallpaper").c_str(), rw.source, img->origW, img->origH, img->w, img->h, PosName(rw.pos),
        double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(f.QuadPart), g_async ? L" (in the background)" : L"");
    return img;
}

// The factory for decodes on the calling thread (the tools, the screensaver). One for the process, never
// released: a static ComPtr would release it at exit, after the command-line tools' CoUninitialize, and
// crash there.
IWICImagingFactory* CallerWic() {
    static IWICImagingFactory* wic = nullptr;
    if (!wic && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        wic = nullptr;
    return wic;
}

// rw's image, decoded now if no copy is kept (a scene's, rw.size 0: whichever copy of the file there is).
ImagePtr ImageFor(const ResolvedWallpaper& rw) {
    if (rw.path.empty()) return nullptr;
    ImagePtr kept;
    {
        Shared l;
        kept = FindImage(rw.path, rw.size ? &rw.mtime : nullptr, rw.size);
    }
    if (kept && !WorthRetrying(*kept)) return kept;
    ImagePtr img = DecodeFile(CallerWic(), rw, kept.get());
    Exclusive l;
    StoreImage(img);
    return img;
}

bool LookupResolved(const RECT& monitorRect, ResolvedWallpaper& out, ULONGLONG* at = nullptr) {
    Shared l;
    for (auto& r : g_resolved)
        if (SameRect(r.rect, monitorRect)) { out = r.rw; if (at) *at = r.at; return true; }
    return false;
}

void StoreResolved(const RECT& monitorRect, const ResolvedWallpaper& rw, ULONGLONG at) {   // under the exclusive g_lock
    for (auto& r : g_resolved)
        if (SameRect(r.rect, monitorRect)) { r.rw = rw; r.at = at; return; }
    g_resolved.push_back({ monitorRect, rw, at });
}

// Without the worker (the tools, the screensaver): what Resolve said for the monitor, asked again
// after a few minutes, or when its file went away. The file's stamp is checked on every use, so a
// picture rewritten in place is decoded again at once.
bool ResolveCached(const RECT& monitorRect, ResolvedWallpaper& out) {
    ULONGLONG at = 0;
    if (LookupResolved(monitorRect, out, &at) && GetTickCount64() - at < kResolveMaxAgeMs &&
        (out.path.empty() || FileInfo(out.path, out.mtime, out.size)))
        return true;
    if (!Resolve(monitorRect, out)) return false;
    Exclusive l;
    StoreResolved(monitorRect, out, GetTickCount64());
    return true;
}

bool SampleWith(const ResolvedWallpaper& rw, const Image* img, const RECT& region, WallpaperSample& out, double dim) {
    const int kCols = 48, kRows = 16;
    double rwid = double(region.right - region.left), rhei = double(region.bottom - region.top);
    if (rwid <= 0 || rhei <= 0) return false;

    const double k = 1.0 - std::clamp(dim, 0.0, 1.0);
    const Lin bg = LinearColorref(rw.bg, k);
    Lin sum{ 0, 0, 0 };
    std::vector<double> l;
    l.reserve(kCols * kRows);
    for (int y = 0; y < kRows; ++y) {
        double sy = region.top + (y + 0.5) * rhei / kRows;
        for (int x = 0; x < kCols; ++x) {
            double sx = region.left + (x + 0.5) * rwid / kCols;
            Lin p = SamplePixel(img, rw, sx, sy, bg, k);
            sum.r += p.r; sum.g += p.g; sum.b += p.b;
            l.push_back(LStar(0.2126 * p.r + 0.7152 * p.g + 0.0722 * p.b));
        }
    }
    const double n = kCols * kRows;
    out.r = sum.r / n; out.g = sum.g / n; out.b = sum.b / n;
    out.lightness = LStar(0.2126 * out.r + 0.7152 * out.g + 0.0722 * out.b);
    SetLightSpread(l, out);
    return true;
}

// ---------------------------------------------------------------- the worker (the clock)
//
// Asking Explorer is a call into another process with no timeout, and decoding a large picture takes
// up to a few hundred ms. The clock's windows are children of Explorer's desktop window, so their
// thread shares input with it: a stall there would freeze the desktop. So the clock asks a thread of
// its own, which keeps g_resolved and g_images up to date and posts g_msg when they changed; samples
// read only what it found.

struct Job {
    std::vector<RECT> rects;   // the monitors to look at
    bool fresh = false;        // ask Explorer even if it answered recently
    ULONGLONG waitUntil = 0;   // keep asking until a monitor's file changes, up to this tick
    LPARAM tag = 0;            // posted back with the answer
};
SRWLOCK g_jobLock = SRWLOCK_INIT;
Job g_job;                     // asked for and not taken yet (requests merge)
bool g_stop = false;
HANDLE g_wake, g_passDone, g_thread;
HWND g_notify;
UINT g_msg;

bool Stopping() {
    AcquireSRWLockShared(&g_jobLock);
    const bool s = g_stop;
    ReleaseSRWLockShared(&g_jobLock);
    return s;
}

bool SameInfo(const ResolvedWallpaper& a, const ResolvedWallpaper& b) {
    return a.path == b.path && a.size == b.size && CompareFileTime(&a.mtime, &b.mtime) == 0 && a.pos == b.pos &&
           a.bg == b.bg && SameRect(a.monitor, b.monitor) && SameRect(a.virtualRect, b.virtualRect);
}

// One look at the job's monitors: true if what one of them shows changed, or is known for the first
// time. newName: a monitor's file is now a different one.
bool Pass(IWICImagingFactory* wic, const Job& job, bool& newName) {
    bool changed = false;
    for (const RECT& rect : job.rects) {
        const ULONGLONG now = GetTickCount64();
        ResolvedWallpaper old, rw;
        ULONGLONG at = 0;
        const bool had = LookupResolved(rect, old, &at);
        rw = old;
        bool ask = !had || job.fresh || now - at >= kResolveMaxAgeMs;
        if (!ask && !rw.path.empty() && !FileInfo(rw.path, rw.mtime, rw.size)) ask = true;   // the file went away
        if (ask && !Resolve(rect, rw)) {   // Explorer can't say now: keep what there is
            Exclusive l;
            if (!had && !HasRect(g_noAnswer, rect)) g_noAnswer.push_back(rect);
            continue;
        }
        if (!had || rw.path != old.path) newName = true;
        if (had && SameInfo(rw, old)) {
            if (ask) { Exclusive l; StoreResolved(rect, rw, now); }
            ImagePtr kept;
            if (!rw.path.empty()) { Shared l; kept = FindImage(rw.path, &rw.mtime, rw.size); }
            if (kept && WorthRetrying(*kept)) {
                ImagePtr img = DecodeFile(wic, rw, kept.get());
                changed |= img->ok;
                Exclusive l;
                StoreImage(img);
            }
            continue;
        }
        // Decoded before it is stored, so a sample never finds a file without its image.
        ImagePtr img;
        if (!rw.path.empty()) {
            {
                Shared l;
                img = FindImage(rw.path, &rw.mtime, rw.size);
            }
            if (!img) img = DecodeFile(wic, rw);
        } else {
            Log(L"wallpaper: no image, solid colour #%02X%02X%02X", GetRValue(rw.bg), GetGValue(rw.bg), GetBValue(rw.bg));
        }
        {
            Exclusive l;
            StoreResolved(rect, rw, ask ? now : at);
            if (img) StoreImage(img);
        }
        changed = true;
    }
    SetEvent(g_passDone);
    return changed;
}

DWORD WINAPI WorkerMain(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        Log(L"wallpaper: no WIC factory on the worker");
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        Job job;
        AcquireSRWLockExclusive(&g_jobLock);
        const bool stop = g_stop;
        job = std::move(g_job);
        g_job = Job();
        ReleaseSRWLockExclusive(&g_jobLock);
        if (stop) break;
        if (job.rects.empty()) continue;
        bool newName = false;
        bool changed = Pass(wic.Get(), job, newName);
        // Windows names the new image a moment after its new wallpaper layer appears: until then, ask again.
        while (!newName && job.waitUntil && GetTickCount64() < job.waitUntil && !Stopping()) {
            Sleep(50);
            Job again = job;
            again.fresh = true;
            changed |= Pass(wic.Get(), again, newName);
        }
        PostMessageW(g_notify, g_msg, changed ? 1 : 0, job.tag);
    }
    wic.Reset();
    CoUninitialize();
    return 0;
}

} // namespace

void InvalidateWallpaperInfo() {
    if (!g_async) {
        Exclusive l;
        g_resolved.clear();
        return;
    }
    // Kept for the samples until the worker has the new answers.
    std::vector<RECT> rects;
    {
        Exclusive l;
        for (auto& r : g_resolved) { r.at = 0; rects.push_back(r.rect); }
    }
    RefreshWallpaper(rects, true);
}

void StartWallpaperWorker(HWND notify, UINT msg) {
    if (g_thread) return;
    g_notify = notify;
    g_msg = msg;
    if (!g_wake) g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_passDone) g_passDone = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_async = true;
    g_thread = CreateThread(nullptr, 0, WorkerMain, nullptr, 0, nullptr);
    if (!g_thread) { g_async = false; Log(L"wallpaper: no worker thread (%lu); sampling on the clock's thread", GetLastError()); }
}

void StopWallpaperWorker() {
    if (!g_thread) return;
    AcquireSRWLockExclusive(&g_jobLock);
    g_stop = true;
    ReleaseSRWLockExclusive(&g_jobLock);
    SetEvent(g_wake);
    // A call into a hung Explorer can't be cut short: wait a moment, then leave it (the process is ending).
    if (WaitForSingleObject(g_thread, 1000) != WAIT_OBJECT_0) {
        Log(L"wallpaper: the worker is still busy; not waiting");
    } else {
        g_stop = false;   // it has ended: StartWallpaperWorker can start another
    }
    CloseHandle(g_thread);
    g_thread = nullptr;
}

void RefreshWallpaper(const std::vector<RECT>& monitors, bool fresh, DWORD waitForNewMs, LPARAM tag) {
    if (!g_async || monitors.empty()) return;
    AcquireSRWLockExclusive(&g_jobLock);
    for (const RECT& m : monitors)
        if (std::none_of(g_job.rects.begin(), g_job.rects.end(), [&](const RECT& r) { return SameRect(r, m); }))
            g_job.rects.push_back(m);
    g_job.fresh = g_job.fresh || fresh;
    if (waitForNewMs) g_job.waitUntil = (std::max)(g_job.waitUntil, GetTickCount64() + waitForNewMs);
    g_job.tag |= tag;
    ReleaseSRWLockExclusive(&g_jobLock);
    SetEvent(g_wake);
}

bool WallpaperKnown(const RECT& monitorRect) {
    if (!g_async) return true;
    Shared l;
    for (auto& r : g_resolved)
        if (SameRect(r.rect, monitorRect)) return r.rw.path.empty() || FindImage(r.rw.path, nullptr, 0);
    return false;
}

bool WaitForWallpaper(const std::vector<RECT>& monitors, DWORD timeoutMs) {
    if (!g_async) return true;
    RefreshWallpaper(monitors, false);
    // Each monitor is waited for once: when Explorer didn't answer in time, or can't tell, a wait at
    // every redraw would hold up the desktop's input each time. Its answer is posted when it comes.
    std::vector<RECT> waitFor;
    {
        Exclusive l;
        for (const RECT& m : monitors)
            if (!HasRect(g_waited, m)) { g_waited.push_back(m); waitFor.push_back(m); }
    }
    auto settled = [](const RECT& m) {
        if (WallpaperKnown(m)) return true;
        Shared l;
        return HasRect(g_noAnswer, m);
    };
    const ULONGLONG end = GetTickCount64() + timeoutMs;
    for (;;) {
        if (std::all_of(waitFor.begin(), waitFor.end(), settled))
            return std::all_of(monitors.begin(), monitors.end(), [](const RECT& m) { return WallpaperKnown(m); });
        const ULONGLONG now = GetTickCount64();
        if (now >= end) return false;
        WaitForSingleObject(g_passDone, (DWORD)(end - now));
    }
}

bool SampleWallpaper(const RECT& monitorRect, const RECT& region, WallpaperSample& out, double dim) {
    ResolvedWallpaper rw;
    ImagePtr img;
    if (g_async) {   // what the worker found; if it hasn't looked at this monitor yet, ask it to
        if (!LookupResolved(monitorRect, rw)) { RefreshWallpaper({ monitorRect }, false); return false; }
        if (!rw.path.empty()) {
            Shared l;
            img = FindImage(rw.path, nullptr, 0);
        }
        if (!rw.path.empty() && !img) return false;
    } else {
        if (!ResolveCached(monitorRect, rw)) return false;
        img = ImageFor(rw);
    }
    return SampleWith(rw, img.get(), region, out, dim);
}

bool SampleWallpaperScene(const WallpaperInfo& scene, const RECT& region, WallpaperSample& out, double dim) {
    ResolvedWallpaper rw;   // no file stamp: the image is the one that was drawn, even if the file changes later
    rw.path = scene.path;
    rw.pos = (DESKTOP_WALLPAPER_POSITION)scene.position;
    rw.bg = scene.bg;
    rw.monitor = scene.monitor;
    rw.virtualRect = scene.virtualRect;
    rw.source = L"scene";
    ImagePtr img;
    if (!rw.path.empty()) {
        if (g_async) {   // never decoded here: the worker keeps the file the desktop shows
            Shared l;
            img = FindImage(rw.path, nullptr, 0);
        } else {
            img = ImageFor(rw);
        }
        if (!img) return false;
    }
    return SampleWith(rw, img.get(), region, out, dim);
}

double LStar(double Y) {
    return Y > 0.008856 ? 116.0 * std::cbrt(Y) - 16.0 : 903.3 * Y;
}

double SrgbToLinear(double c) {
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}

void SetLightSpread(std::vector<double>& l, WallpaperSample& out) {
    if (l.empty()) { out.lightLo = out.lightHi = out.lightness; return; }
    const size_t lo = l.size() / 10, hi = l.size() - 1 - l.size() / 10;
    std::nth_element(l.begin(), l.begin() + lo, l.end());
    out.lightLo = l[lo];
    std::nth_element(l.begin(), l.begin() + hi, l.end());
    out.lightHi = l[hi];
}

bool WallpaperScene(const RECT& monitorRect, WallpaperInfo& out) {
    ResolvedWallpaper rw;
    if (g_async) {
        if (!LookupResolved(monitorRect, rw)) { RefreshWallpaper({ monitorRect }, false); return false; }
    } else if (!ResolveCached(monitorRect, rw)) {
        return false;
    }
    out.path = rw.path;
    out.position = (int)rw.pos;
    out.bg = rw.bg;
    out.monitor = rw.monitor;
    out.virtualRect = rw.virtualRect;
    return true;
}

bool WallpaperFile(const RECT& monitorRect, std::wstring& path, int& position, COLORREF& bg) {
    WallpaperInfo w;
    if (!WallpaperScene(monitorRect, w)) return false;
    path = w.path;
    position = w.position;
    bg = w.bg;
    return true;
}
