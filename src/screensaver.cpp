// The screensaver (Overlook.scr), and the settings window's live preview of the clock and the screensaver.
#include "app.h"
#include "color.h"
#include "icons.h"
#include "media.h"
#include "weather.h"
#include "weatherline.h"
#include "settingsui.h"
#include "settingswindow.h"
#include <shellapi.h>
#include <cmath>

using namespace app;

// ------------------------------------------------------------------ screensaver
// Overlook.exe copied to Overlook.scr is a screensaver. Windows starts it with /s to run, /p <hwnd>
// to draw into the small preview in Screen Saver Settings, and /c (or nothing) to configure. It is
// a process of its own next to a running clock: no single-instance mutex, no tray, no desktop host.
// Each monitor gets a black, topmost window; the monitors in the Monitor= set show the clock in
// their own settings, centred and drifting slowly (burn-in care for screens left on for hours). The windows
// are drawn while still see-through and then fade in over the desktop (not with animation effects off).
// Any key, click or real mouse move ends it. "On resume, display logon screen" is Windows' own.
namespace app {

const UINT_PTR kSaverMinuteTimer = 2;   // on g_saver.ctl, like the ones below (kAnimTimer is 1, on each window)
const int kSaverMouseSlack = 10;        // px the pointer may wander (jitter) before it counts

struct SaverState {
    bool preview = false;
    POINT mouse{};                                  // pointer position at start (/s)
    ULONGLONG startedAt = 0;                        // GetTickCount64() at start, and again once it is running
    HWND ctl = nullptr;                             // gets the timers and messages: a hidden window (/s), or the preview's
    std::vector<HWND> windows;                      // one per monitor (/s), or the preview's
    // The displays (/s): what the clocks were built for, and a change being followed.
    std::vector<MonitorInfo> monitors;              // as SaverBuildClocks last saw them
    RECT virt{};                                    // the virtual screen then
    bool arranging = false;                         // windows are being made or removed (their messages come back here)
    bool settling = false;                          // from a display change until the clocks are built for it
    bool rebuild = false;                           // a window was made or removed since the clocks were built
    bool hadForeground = false;                     // before the display change
    bool concealed = false;                         // the first pictures are being drawn: windows are see-through
    int recoverTries = 0;                           // SaverRecover: attempts so far
    int backdropTries = 0;                          // more looks at a wallpaper Explorer couldn't name yet
    // The weather (/s): fetched here when the clock isn't doing it.
    bool weatherBusy = false;
    int weatherFailures = 0;
    ULONGLONG weatherNextTry = 0;                   // GetTickCount64()
    std::vector<std::unique_ptr<Clock>> clocks;     // the windows that show a clock
};
SaverState g_saver;

const UINT_PTR kSaverDebugDriftTimer = 3;   // DebugMode: a drift step every few seconds
const ULONGLONG kSaverDebugStepSec = 5;
const UINT_PTR kSaverDisplayTimer = 4;      // the displays have settled after a change
const UINT_PTR kSaverRecoverTimer = 5;      // the composition couldn't be rebuilt yet: try again
const UINT_PTR kSaverFadeTimer = 6;         // the fade-in at the start is over
const UINT kSaverRecoverMs = 2000;
const int kSaverRecoverTries = 30;
const UINT kSaverDisplayMs = 500;           // (a monitor coming back sends several changes)
const UINT kSaverMediaWaitMs = 700;         // the first picture waits this long at most for what is playing
const UINT kSaverBackdropRetryMs = 2000;
const int kSaverBackdropTries = 3;
// The clock fetches every 30 minutes; only a reading older than that has nobody refreshing it (no clock
// running, or one that waits because the session is locked).
const ULONGLONG kSaverWeatherMaxAgeSec = 35 * 60;

// Seconds between drift steps: ScreensaverDriftMinutes, or a few seconds in DebugMode (to watch it).
ULONGLONG SaverStepSec(const Settings& s) {
    return g_s.debugMode ? kSaverDebugStepSec : (ULONGLONG)std::max(1L, lround(s.screensaverDriftMinutes)) * 60;
}

// The drift (ScreensaverDrift): +-6% of the screen up and down, and across with "both"; none with
// "off". One step every ScreensaverDriftMinutes, at a minute change (its transition glides the text
// there), along waves of 37 and 47 steps, so a step is at most about 1% of the screen.
POINT SaverDrift(const RECT& mon, const Settings& s) {
    if (_wcsicmp(s.screensaverDrift.c_str(), L"off") == 0) return { 0, 0 };
    const bool sideways = _wcsicmp(s.screensaverDrift.c_str(), L"both") == 0;
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    const ULONGLONG sec = ((ULONGLONG(ft.dwHighDateTime) << 32) | ft.dwLowDateTime) / 10000000;
    const double step = double(sec / SaverStepSec(s));
    const double tau = 6.283185307179586;
    const int w = mon.right - mon.left, h = mon.bottom - mon.top;
    return { sideways ? (LONG)lround(0.06 * w * std::sin(tau * step / 47)) : 0,
             (LONG)lround(0.06 * h * std::sin(tau * step / 37 + 1.0)) };
}

// The screensaver's frame on `c` (its monitor, settings and backdrop), laid out, placed and coloured, not yet
// drawn. noDrift: the preview's fixed place; noMedia: no now-playing line (the /p preview).
bool SaverBuild(Clock& c, bool noDrift, bool noMedia, Shown& f, FrameText& tx) {
    Settings s = c.s;
    // ScreensaverPosition=centre: the whole block (date to the last line) centred on the screen; =desktop: where the
    // desktop clock sits (Position, VerticalPosition, HorizontalOffset); else a Position of its own, on the whole
    // screen: no taskbar or icons here, nor a nudge made for the desktop.
    const std::wstring place = SaverPlace(s.screensaverPosition);
    const bool centred = place == L"centre";
    MonitorInfo mon = c.mon;
    if (place != L"desktop") {
        s.position = centred ? L"top" : place;   // (top: the centred layout)
        s.horizontalOffset = 0;
        mon.work = RECT{};
    }
    const bool corner = PlaceOf(s).corner;
    SYSTEMTIME t; GetLocalTime(&t);
    if (s.nightDim && IsNight(t, NowUtc(), s)) s.opacity = s.nightOpacity;
    tx.date = FormatDate(t, s);
    tx.time = FormatTime(t, s);
    WeatherReading wr;
    const bool haveWeather = !g_s.weatherCity.empty() && WeatherLatest(g_s.weatherCity, wr);
    tx.media = noMedia ? std::wstring() : MediaText(s, &tx.mediaPaused);
    if (!PrepareFitted(g_r, s, c.mon.dpi, tx.date, tx.time, haveWeather ? &wr : nullptr, NowUtc(), g_s.weatherFahrenheit,
                       f.lay, &tx.weather, nullptr, tx.media, RoomFor(mon, s, 0)))
        return false;
    if (tx.mediaPaused) f.lay.mediaAlpha = (float)(s.nowPlayingPausedOpacity / 100.0);
    const ClockGeometry& g = f.lay.g;
    const int monW = c.mon.rc.right - c.mon.rc.left, monH = c.mon.rc.bottom - c.mon.rc.top;
    const POINT d = noDrift ? POINT{ 0, 0 } : SaverDrift(c.mon.rc, c.s);
    POINT pos;
    if (!centred) {
        pos = DesktopPos(mon.rc, mon.work, mon.dpi, s, g);   // (the preview's dpi is scaled down with it)
    } else {
        pos = { c.mon.rc.left + monW / 2 - g.anchorX, c.mon.rc.top + monH / 2 - (g.lines.top + g.lines.bottom) / 2 };
    }
    // Plus the drift, kept on the screen, and in a corner or at its own top a little off its edges: there it turns back.
    auto keepOn = [](LONG v, LONG by, LONG lo, LONG hi) {
        if (lo > hi) return v + by;
        v = std::clamp(v, lo, hi) + by;
        return std::clamp(v < lo ? 2 * lo - v : v > hi ? 2 * hi - v : v, lo, hi);
    };
    const int off = corner || place == L"top" ? CornerMargin(c.mon.rc) / 3 : 0;
    pos.x = keepOn(pos.x, d.x, c.mon.rc.left - g.lines.left + off, c.mon.rc.right - g.lines.right - off);
    pos.y = keepOn(pos.y, d.y, c.mon.rc.top - g.lines.top + off, c.mon.rc.bottom - g.lines.bottom - off);
    f.color = s.color;   // light text on black
    f.dark = false;
    if (c.wall) {
        // The desktop clock's colour logic, against the darkened wallpaper under the lines. This window's
        // px -> the wallpaper monitor's (the same in /s; the preview is a scaled copy).
        auto real = [&c](RECT r) {
            auto x = [&c](LONG v) { return c.wallRc.left + (LONG)lround((v - c.mon.rc.left - c.wallShift.x) / c.wallK); };
            auto y = [&c](LONG v) { return c.wallRc.top + (LONG)lround((v - c.mon.rc.top - c.wallShift.y) / c.wallK); };
            return RECT{ x(r.left), y(r.top), x(r.right), y(r.bottom) };
        };
        MonitorInfo wm = c.mon;
        wm.rc = c.wallRc;
        RECT ink = g.ink, lines = g.lines;
        OffsetRect(&ink, pos.x, pos.y);
        OffsetRect(&lines, pos.x, pos.y);
        ChooseColour(s, wm, real(ink), c.darkState, f.color, f.dark, c.wallDim, &c.wallScene);
        const Legibility leg = LegibilityOver(s, wm, real(lines), f.color, f.dark, c.wallDim, &c.wallScene);   // (may change the colour)
        ApplyLegibility(s, leg, f.color, f.dark, f.lay);
        if (c.darkState >= 0) c.darkState = f.dark ? 1 : 0;
    }
    f.rc = { pos.x, pos.y, pos.x + g.width, pos.y + g.height };
    f.win = c.mon.rc;
    f.hwnd = c.hwnd;
    wchar_t col[64]; swprintf_s(col, L"|%06X|%.0f|%d|%.2f|%.2f", (unsigned)f.color, s.opacity, f.dark ? 1 : 0, f.lay.legibility, f.lay.secondaryAlpha);
    f.dateKey = tx.date + col;
    f.weatherKey = tx.weather + col;
    f.mediaKey = tx.media + col + (tx.mediaPaused ? L"|paused " + std::to_wstring(std::lround(f.lay.mediaAlpha * 100)) : L"");
    f.key = f.dateKey + L"|" + tx.time + L"|" + tx.weather + L"|" + f.mediaKey;
    return true;
}

void SaverRender(Clock& c, bool animate) {
    Shown f;
    FrameText tx;
    if (!SaverBuild(c, g_saver.preview, g_saver.preview, f, tx)) return;
    if (c.cur.bmp && c.cur.key == f.key && EqualRect(&c.cur.rc, &f.rc)) return;
    f.bmp = g_r.RenderFrame(f.lay, f.color, f.dark);
    if (!f.bmp) return;
    const bool wantAnim = animate && c.s.transitionMs > 0 && c.cur.bmp && c.cur.lay.dpi == f.lay.dpi;
    StopAnimation(c);
    Shown from = std::move(c.cur);
    c.cur = std::move(f);
    if (wantAnim && StartTransition(c, from)) {
        c.animating = true;
        SetTimer(c.hwnd, kAnimTimer, (UINT)FadeMs(c.s) + 60, nullptr);
    } else {
        ShowSingle(c);
    }
}

// ScreensaverBackground=wallpaper: draws the wallpaper `monRc` shows (k times its size, its top left
// corner at shift: the preview is a small copy) under the clock, darkened by ScreensaverWallpaperDim. It is
// drawn once; the clock's text colour is then chosen against it. If it can't be read the monitor stays black.
void SaverBackdrop(Clock& c, const RECT& monRc, double k, POINT shift) {
    if (!c.s.screensaverWallpaper) return;
    WallpaperInfo w;
    if (!WallpaperScene(monRc, w)) { Log(L"screensaver: no wallpaper information, black instead"); return; }
    const double dim = c.s.screensaverWallpaperDim / 100.0;
    const SIZE size{ c.mon.rc.right - c.mon.rc.left, c.mon.rc.bottom - c.mon.rc.top };
    if (!g_r.ShowBackdrop(c.hwnd, w.path, w.position, w.bg, w.monitor, w.virtualRect, size, k, shift, dim)) return;
    c.wall = true;
    c.wallScene = w;   // the colour is judged against this image, even if the desktop's changes while the saver runs
    c.wallDim = dim;
    c.wallK = k;
    c.wallShift = shift;
    c.wallRc = monRc;
}

void SaverRenderAll(bool animate) { for (auto& c : g_saver.clocks) SaverRender(*c, animate); }

// ------------------------------------------------------------------ the settings window's live preview

// What the weather effect is called in the preview's chip.
const wchar_t* FxName(const weatherfx::Params& p) {
    switch (p.kind) {
    case weatherfx::Kind::Clouds: return L"Clouds";
    case weatherfx::Kind::Rain: return p.lightning ? L"Thunderstorm" : p.icy ? L"Sleet" : L"Rain";
    case weatherfx::Kind::Snow: return L"Snow";
    case weatherfx::Kind::Fog: return L"Fog";
    case weatherfx::Kind::Sun: return p.isDay ? L"Sun" : L"Moon and stars";
    default: return L"";
    }
}

RECT g_previewRc{};

// SettingsHost::preview: monitor `h` as the desktop clock (or, saver, the screensaver without its drift)
// shows it, w x h px. The desktop's own frame is reused when its clock is on screen; otherwise (clock
// switched off, or not drawn yet) the frame is built here, with no window involved.
bool PreviewForSettings(HMONITOR h, bool saver, UINT pw, UINT ph, SettingsPreview& out) {
    const std::vector<Wanted> wanted = WantedClocks(true);
    const Wanted* w = nullptr;
    for (const Wanted& x : wanted) if (x.mon.handle == h) w = &x;
    if (!w || !pw || !ph) return false;
    const RECT& mrc = w->mon.rc;
    g_previewRc = mrc;   // its wallpaper is followed even with no clock on it
    WallpaperInfo wi;
    const bool haveWall = WallpaperScene(mrc, wi);
    ClockRenderer::PreviewScene scene;
    scene.mon = scene.virt = mrc;
    scene.bg = RGB(0x20, 0x20, 0x20);
    if (haveWall) { scene.path = wi.path; scene.position = wi.position; scene.bg = wi.bg; scene.mon = wi.monitor; scene.virt = wi.virtualRect; }

    ComPtr<ID2D1Bitmap1> bmp;
    RECT frameRc{};
    Shown local;
    FrameText tx;
    if (!saver) {
        for (auto& c : g_clocks)
            if (c->mon.handle == h && c->cur.bmp) {
                bmp = c->cur.bmp;
                frameRc = c->cur.rc;
                JudgeOpacity(c->s, c->mon, c->cur, out);
            }
        if (!bmp) {
            int darkState = -1;
            if (!BuildDesktopFrame(w->s, w->mon, nullptr, darkState, local, tx)) return false;
            local.bmp = g_r.RenderFrame(local.lay, local.color, local.dark);
            if (!local.bmp) return false;
            bmp = local.bmp;
            frameRc = local.rc;
            JudgeOpacity(w->s, w->mon, local, out);
        }
        Clock tmp;   // the effect this monitor would show (the clock itself may be off)
        tmp.mon = w->mon;
        tmp.s = w->s;
        const weatherfx::Params p = FxParamsFor(tmp);
        if (p.kind != weatherfx::Kind::None) out.effect = FxName(p);
    } else {
        Clock tmp;
        tmp.mon = w->mon;
        tmp.s = w->s;
        if (w->s.screensaverWallpaper && haveWall) {   // the wallpaper, darkened; the colour is judged against it
            tmp.wall = true;
            tmp.wallScene = wi;
            tmp.wallDim = w->s.screensaverWallpaperDim / 100.0;
            tmp.wallK = 1;
            tmp.wallRc = mrc;
            scene.dim = tmp.wallDim;
        } else {   // light text on black
            scene.path.clear();
            scene.bg = 0;
        }
        if (!SaverBuild(tmp, true, false, local, tx)) return false;
        local.bmp = g_r.RenderFrame(local.lay, local.color, local.dark);
        if (!local.bmp) return false;
        bmp = local.bmp;
        frameRc = local.rc;
    }
    const std::vector<ClockRenderer::ScenePart> parts{ { bmp.Get(), { (float)(frameRc.left - mrc.left), (float)(frameRc.top - mrc.top) }, 1.f } };
    if (!g_r.RenderPreview(scene, { (LONG)pw, (LONG)ph }, parts, out.pbgra, out.pitch)) return false;
    out.w = pw;
    out.h = ph;
    return true;
}

void PreviewRelease() {
    g_previewRc = RECT{};
    g_r.ReleasePreview();
}

// --settings-shot: the same with made-up content (a neutral clock, 18 degrees, a made-up track) over
// --wallpaper <image> or a neutral gradient; nothing is read from the desktop or the ini.
ClockRenderer* g_shotRenderer;
std::wstring g_shotWallpaper;

bool PreviewForShot(HMONITOR h, bool saver, UINT pw, UINT ph, SettingsPreview& out) {
    if (!g_shotRenderer || !pw || !ph) return false;
    ClockRenderer& r = *g_shotRenderer;
    const bool second = h == (HMONITOR)2;
    const RECT mrc = second ? RECT{ 2560, 0, 5120, 1440 } : RECT{ 0, 0, 2560, 1440 };
    const UINT dpi = 120;
    Settings s;
    if (second) { s.hour24 = false; s.opacity = 60; }
    SYSTEMTIME t{};
    t.wYear = 2026; t.wMonth = 12; t.wDayOfWeek = 2; t.wDay = 1; t.wHour = 10; t.wMinute = 9;
    WeatherReading wr;
    wr.valid = true;
    wr.place = L"Oslo";
    wr.temp = 18; wr.high = 21; wr.low = 12;
    wr.code = 3;
    GetSystemTimeAsFileTime(&wr.fetchedUtc);
    std::wstring media(1, icon::Music);
    media += L" Low Tide — Field Notes";
    FrameLayout lay;
    if (!PrepareFitted(r, s, dpi, FormatDate(t, s), FormatTime(t, s), &wr, NowUtc(), false, lay, nullptr, nullptr, media)) return false;
    const ClockGeometry& g = lay.g;
    const int monW = mrc.right - mrc.left, monH = mrc.bottom - mrc.top;
    POINT pos;
    if (saver && _wcsicmp(s.screensaverPosition.c_str(), L"desktop") != 0)
        pos = { mrc.left + monW / 2 - g.anchorX, mrc.top + monH / 2 - (g.lines.top + g.lines.bottom) / 2 };
    else
        pos = DesktopPos(mrc, mrc, dpi, s, g);
    bool dark = false;
    if (!saver && !g_shotWallpaper.empty()) {   // dark text on a light picture, as Auto-contrast would
        RECT ink = g.ink;
        OffsetRect(&ink, pos.x - mrc.left, pos.y - mrc.top);
        WallpaperSample ws;
        dark = r.SampleImage(g_shotWallpaper, { monW, monH }, ink, ws) && ws.lightness > s.brightThreshold;
    }
    ComPtr<ID2D1Bitmap1> bmp = r.RenderFrame(lay, dark ? s.darkColor : s.color, dark);
    if (!bmp) return false;
    ClockRenderer::PreviewScene scene;
    scene.mon = scene.virt = mrc;
    scene.path = g_shotWallpaper;
    scene.gradient = g_shotWallpaper.empty();
    if (saver) scene.dim = s.screensaverWallpaperDim / 100.0;
    const std::vector<ClockRenderer::ScenePart> parts{ { bmp.Get(), { (float)(pos.x - mrc.left), (float)(pos.y - mrc.top) }, 1.f } };
    if (!r.RenderPreview(scene, { (LONG)pw, (LONG)ph }, parts, out.pbgra, out.pitch)) return false;
    out.w = pw;
    out.h = ph;
    if (!saver) out.effect = L"Rain";
    return true;
}

void SaverScheduleMinute() {
    if (!g_saver.ctl) return;
    SYSTEMTIME t; GetLocalTime(&t);
    SetCoalescableTimer(g_saver.ctl, kSaverMinuteTimer, (59 - t.wSecond) * 1000 + (1000 - t.wMilliseconds) + 40,
                        nullptr, TIMERV_NO_COALESCING);
}

void SaverQuit(const wchar_t* why) {
    if (g_saver.preview) return;
    Log(L"screensaver: ended by %s", why);
    PostQuitMessage(0);
}

// ------------------------------------------------------------------ the screensaver's weather

// Every minute: takes over the reading a running clock saved, or fetches one when nobody has for a while.
// The clock is a process of its own, so its readings only reach this one through the cache file.
void SaverWeather() {
    if (g_saver.preview || g_s.weatherCity.empty() || g_saver.clocks.empty()) return;
    if (WeatherReloadCache(g_s.weatherCity)) Log(L"screensaver: took over the clock's new weather reading");
    WeatherReading r;
    if (WeatherLatest(g_s.weatherCity, r) && r.fahrenheit == g_s.weatherFahrenheit) {
        const ULONGLONG at = (ULONGLONG(r.fetchedUtc.dwHighDateTime) << 32) | r.fetchedUtc.dwLowDateTime, now = NowUtc();
        if (now < at || (now - at) / 10000000 < kSaverWeatherMaxAgeSec) return;
    }
    if (g_saver.weatherBusy || GetTickCount64() < g_saver.weatherNextTry) return;
    WeatherRequest q;
    q.city = g_s.weatherCity;
    q.fahrenheit = g_s.weatherFahrenheit;
    q.rainHours = (int)g_s.rainHours;
    q.airQuality = false;
    for (auto& c : g_saver.clocks) q.airQuality |= c->s.airQuality;
    g_saver.weatherBusy = WeatherFetchAsync(g_saver.ctl, WM_APP_WEATHER, q);
    if (g_saver.weatherBusy) Log(L"screensaver: fetching the weather");
}

void SaverWeatherDone(bool ok) {
    g_saver.weatherBusy = false;
    if (ok) {
        g_saver.weatherFailures = 0;
        g_saver.weatherNextTry = 0;
        SaverRenderAll(true);
        return;
    }
    static const UINT kRetryMin[] = { 1, 2, 5, 10, 15 };   // as the clock does
    const UINT delay = kRetryMin[std::min(g_saver.weatherFailures++, 4)];
    g_saver.weatherNextTry = GetTickCount64() + delay * 60000ull;
    Log(L"screensaver: weather failed (%s), retrying in %u min", PrivateIn(WeatherLastError(), g_s.weatherCity).c_str(), delay);
}

// ------------------------------------------------------------------ the screensaver's windows

RECT VirtualScreen() {
    const int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    return { x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN) };
}

bool SaverForeground() {
    DWORD pid = 0;
    const HWND w = GetForegroundWindow();
    return w && GetWindowThreadProcessId(w, &pid) && pid == GetCurrentProcessId();
}

// Tells a running clock to look again, so its effects pause underneath (and resume after).
void SaverTellClock() {
    if (HANDLE e = OpenEventW(EVENT_MODIFY_STATE, FALSE, kSaverEventName)) { SetEvent(e); CloseHandle(e); }
    else Log(L"screensaver: no clock watching for it (%lu)", GetLastError());   // none running, or no effects
}

// The first pictures are drawn: the windows fade in over the desktop, all in the same frame. When Windows starts
// the screensaver by itself, it runs on a desktop of its own, empty and dark (with or without "On resume, display
// logon screen"): it fades from that.
void SaverFadeIn() {
    g_saver.concealed = false;
    bool fading = false;
    for (HWND h : g_saver.windows) fading |= g_r.Reveal(h, kSaverFadeMs / 1000.0);
    if (!fading) { SaverTellClock(); return; }
    g_r.Commit();
    SetTimer(g_saver.ctl, kSaverFadeTimer, kSaverFadeMs + 60, nullptr);
}

void SaverFadedIn() {
    KillTimer(g_saver.ctl, kSaverFadeTimer);
    for (HWND h : g_saver.windows) g_r.Reveal(h, 0);
    g_r.Commit();
    SaverTellClock();   // (not before: its rain is still seen through the fade)
}

// A topmost window over a monitor, black until something is drawn on it.
HWND SaverWindow(const RECT& rc) {
    // No redirection bitmap (a full-screen GDI surface per monitor, ~33 MB at 4K, under the
    // composition one): the black is a composition layer too, shown before the window is.
    const int mw = rc.right - rc.left, mh = rc.bottom - rc.top;
    HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kSaverClass, L"Overlook",
                                WS_POPUP, rc.left, rc.top, mw, mh, nullptr, nullptr, g_inst, nullptr);
    if (hwnd && g_saver.concealed) g_r.Conceal(hwnd);   // (if it can't, the window is black at once)
    if (hwnd && !g_r.ShowSolid(hwnd, SIZE{ mw, mh }, RGB(0, 0, 0))) {   // then GDI's black, as before
        Log(L"screensaver: no composition black, using a redirected window");
        g_r.ReleaseTarget(hwnd);
        DestroyWindow(hwnd);
        hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kSaverClass, L"Overlook", WS_POPUP,
                               rc.left, rc.top, mw, mh, nullptr, nullptr, g_inst, nullptr);
    }
    if (hwnd) ShowWindow(hwnd, SW_SHOW);
    return hwnd;
}

// Makes sure a window covers each monitor exactly: a monitor that is new, moved or resized gets a new
// (black) one first, then the windows that fit no monitor go, with their clocks. Cheap when nothing changed.
void SaverCover() {
    const auto mons = EnumMonitors();
    if (mons.empty()) return;   // between two modes: another change follows
    g_saver.arranging = true;
    std::vector<HWND> left = g_saver.windows, now;
    for (const MonitorInfo& m : mons) {
        // (its real rect: Windows moves the windows of a monitor that goes away)
        const auto fits = std::find_if(left.begin(), left.end(), [&](HWND h) {
            RECT r;
            return GetWindowRect(h, &r) && EqualRect(&r, &m.rc);
        });
        if (fits != left.end()) {
            now.push_back(*fits);
            left.erase(fits);
        } else if (const HWND h = SaverWindow(m.rc)) {
            now.push_back(h);
            g_saver.rebuild = true;
        }
    }
    if (!now.empty()) {
        g_saver.windows = now;
        // The foreground moves to a window that stays before the one holding it goes.
        if (!left.empty() && SaverForeground()) SetForegroundWindow(now.front());
        for (HWND h : left) {
            std::erase_if(g_saver.clocks, [h](const auto& c) { return c->hwnd == h; });
            g_r.ReleaseTarget(h);
            DestroyWindow(h);
            g_saver.rebuild = true;
        }
    }
    g_saver.arranging = false;
}

void SaverAddClock(HWND hwnd, const MonitorInfo& mon, const Settings& s) {
    auto c = std::make_unique<Clock>();
    c->mon = mon;
    c->s = s;
    c->hwnd = hwnd;
    c->winRc = mon.rc;
    g_saver.clocks.push_back(std::move(c));
}

// Whether a monitor of the Monitor= set shows its clock. One whose desktop clock is hidden (HideClocks, the tray
// menu, Show=0) stays black unless ScreensaverHiddenMonitors (the default) shows its clock here too.
bool SaverShows(const Wanted& w) {
    return g_s.screensaverHiddenMonitors || !(g_s.hideClocks || w.trayHidden || !w.s.show);
}

// Starts following what is playing if a clock has the now-playing line.
void SaverWatchMedia(const std::vector<Wanted>& wanted) {
    bool media = false;
    for (const Wanted& w : wanted) media |= w.s.nowPlaying && SaverShows(w);
    if (!media || g_mediaOn) return;
    MediaSetApps(g_s.nowPlayingApps);   // the same apps as the desktop clock (none set = every app)
    g_mediaOn = MediaWatchStart(g_saver.ctl, WM_APP_MEDIA);
}

// The clocks, each with its monitor's settings, on the windows SaverCover made. After a display change all
// are built again, as another monitor may now be the primary one, the left one...; a window that stays
// keeps showing its old picture until the new one is drawn.
void SaverBuildClocks() {
    const auto old = std::move(g_saver.clocks);
    g_saver.clocks.clear();
    for (auto& c : old) KillTimer(c->hwnd, kAnimTimer);
    g_saver.monitors = EnumMonitors();
    g_saver.virt = VirtualScreen();
    g_saver.rebuild = false;
    const auto wanted = WantedClocks(true);
    for (const MonitorInfo& m : g_saver.monitors) {
        const auto at = std::find_if(g_saver.windows.begin(), g_saver.windows.end(), [&](HWND h) {
            RECT r;
            return GetWindowRect(h, &r) && EqualRect(&r, &m.rc);
        });
        if (at == g_saver.windows.end()) continue;
        const HWND hwnd = *at;
        const Clock* before = nullptr;
        for (auto& c : old) if (c->hwnd == hwnd) before = c.get();
        bool clock = false, wall = false;
        for (const Wanted& w : wanted) {
            if (w.mon.handle != m.handle) continue;
            if (SaverShows(w)) {
                SaverAddClock(hwnd, m, w.s);
                SaverBackdrop(*g_saver.clocks.back(), m.rc, 1, {});
                clock = true;
                wall = g_saver.clocks.back()->wall;
            }
            break;
        }
        // What the window showed before and shouldn't any more.
        if (before && !clock) g_r.ReleaseTarget(hwnd);
        if (before && (!clock || (before->wall && !wall)))
            g_r.ShowSolid(hwnd, SIZE{ m.rc.right - m.rc.left, m.rc.bottom - m.rc.top }, RGB(0, 0, 0));
    }
    SaverWatchMedia(wanted);
}

// The composition device was lost (a driver reset, say): nothing drawn on it shows or changes any more. New
// devices, then each window's black, wallpaper and clock again. The driver may need a moment, and until the
// black is back the desktop can show through: tried again every 2 s, for a minute.
void SaverRecover() {
    KillTimer(g_saver.ctl, kSaverRecoverTimer);
    g_r.ResetDevices();
    bool ok = true;
    if (!g_saver.preview)   // (the preview's window has GDI's black)
        for (HWND h : g_saver.windows) {
            RECT r{};
            GetWindowRect(h, &r);
            ok &= g_r.ShowSolid(h, SIZE{ r.right - r.left, r.bottom - r.top }, RGB(0, 0, 0));
        }
    for (auto& c : g_saver.clocks) {
        StopAnimation(*c);
        c->cur = Shown();   // (its bitmaps were the old device's)
        if (!ok || !c->wall) continue;
        c->wall = false;
        c->darkState = -1;
        const RECT rc = c->wallRc;
        SaverBackdrop(*c, rc, c->wallK, c->wallShift);   // (black if it can't be read now, as at the start)
    }
    if (ok) SaverRenderAll(false);
    if (ok && !g_r.DeviceLost()) {
        g_saver.recoverTries = 0;
        Log(L"screensaver: composition rebuilt");
    } else if (++g_saver.recoverTries <= kSaverRecoverTries) {
        SetTimer(g_saver.ctl, kSaverRecoverTimer, kSaverRecoverMs, nullptr);
    } else {   // whatever can be shown; the next loss, or a display change, starts afresh
        g_saver.recoverTries = 0;
        for (auto& c : g_saver.clocks) c->wall = false;
        SaverRenderAll(false);
        Log(L"screensaver: composition not rebuilt");
    }
}

// A display change: every monitor is covered at once, black where the picture no longer fits; the clocks
// follow when the changes stop coming (SaverDisplaysSettled).
void SaverDisplayChanged() {
    if (g_saver.preview || !g_saver.ctl) return;
    if (!g_saver.settling) g_saver.hadForeground = SaverForeground();
    g_saver.settling = true;
    g_saver.backdropTries = 0;
    GetCursorPos(&g_saver.mouse);   // Windows moves the pointer when its monitor goes: not the user
    SetTimer(g_saver.ctl, kSaverDisplayTimer, kSaverDisplayMs, nullptr);
    if (!g_saver.arranging) SaverCover();   // (else a message from a window being made: the timer looks again)
}

void SaverDisplaysSettled() {
    KillTimer(g_saver.ctl, kSaverDisplayTimer);
    SaverCover();
    const auto mons = EnumMonitors();
    if (mons.empty()) {   // no display at all for now
        SetTimer(g_saver.ctl, kSaverDisplayTimer, kSaverBackdropRetryMs, nullptr);
        return;
    }
    const bool same = std::equal(mons.begin(), mons.end(), g_saver.monitors.begin(), g_saver.monitors.end(),
        [](const MonitorInfo& a, const MonitorInfo& b) {
            return EqualRect(&a.rc, &b.rc) && a.dpi == b.dpi && a.primary == b.primary && a.device == b.device && a.name == b.name;
        });
    if (!same || g_saver.rebuild || g_saver.backdropTries) {
        InvalidateWallpaperInfo();   // Explorer's answers go by the monitors' places
        SaverBuildClocks();
        SaverRenderAll(false);
        Log(L"screensaver: display change, %zu window(s) and %zu clock(s) now", g_saver.windows.size(), g_saver.clocks.size());
        // Explorer can take longer than us to follow: until it knows the monitors as they are now, look again.
        bool missing = false;
        for (auto& c : g_saver.clocks)
            missing |= c->s.screensaverWallpaper && (!c->wall || !EqualRect(&c->wallScene.monitor, &c->mon.rc));
        if (missing && g_saver.backdropTries < kSaverBackdropTries) {
            ++g_saver.backdropTries;
            SetTimer(g_saver.ctl, kSaverDisplayTimer, kSaverBackdropRetryMs, nullptr);
        } else {
            g_saver.backdropTries = 0;
        }
    } else {
        Log(L"screensaver: display change, nothing different");
    }
    if (!g_saver.settling) return;   // (another look for a wallpaper)
    g_saver.settling = false;
    GetCursorPos(&g_saver.mouse);
    // The change may have cost the foreground, and with it the keyboard that ends the screensaver.
    if (g_saver.hadForeground && !SaverForeground()) {
        SetForegroundWindow(g_saver.windows.front());
        if (!SaverForeground()) SaverQuit(L"deactivation");
    }
}

LRESULT CALLBACK SaverProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TIMER:
        if (wp == kAnimTimer) {
            KillTimer(hwnd, kAnimTimer);
            for (auto& c : g_saver.clocks)
                if (c->hwnd == hwnd) { c->animating = false; ShowSingle(*c); }
        } else if (wp == kSaverDebugDriftTimer) {
            SaverRenderAll(true);
        } else if (wp == kSaverDisplayTimer) {
            SaverDisplaysSettled();
        } else if (wp == kSaverMinuteTimer) {
            const RECT v = VirtualScreen();
            if (!g_saver.preview && !g_saver.settling && !EqualRect(&v, &g_saver.virt)) SaverDisplayChanged();   // (a change nobody told us of)
            SaverWeather();
            SaverRenderAll(true);
            if (g_r.DeviceLost()) SaverRecover();   // (noticed as the new minute was put on screen)
            SaverScheduleMinute();
        } else if (wp == kSaverFadeTimer) {
            SaverFadedIn();
            if (g_r.DeviceLost()) SaverRecover();
        } else if (wp == kSaverRecoverTimer) {
            SaverRecover();
        }
        return 0;
    case WM_APP_MEDIA:
        SaverRenderAll(true);
        return 0;
    case WM_APP_WEATHER:   // a fetch of ours finished
        SaverWeatherDone(wp != 0);
        return 0;
    case WM_DISPLAYCHANGE:   // (every window gets it: once is enough)
        if (hwnd == g_saver.ctl) SaverDisplayChanged();
        break;
    case WM_DPICHANGED:
        if (g_saver.preview) break;
        SaverDisplayChanged();
        return 0;
    case WM_SETCURSOR:
        if (!g_saver.preview) { SetCursor(nullptr); return TRUE; }
        break;
    case WM_MOUSEMOVE:
        if (!g_saver.preview) {
            POINT p; GetCursorPos(&p);
            const RECT v = VirtualScreen();
            if (!g_saver.settling && !EqualRect(&v, &g_saver.virt)) SaverDisplayChanged();   // (its message is on the way)
            if (g_saver.settling) { g_saver.mouse = p; return 0; }
            if (std::abs(p.x - g_saver.mouse.x) > kSaverMouseSlack || std::abs(p.y - g_saver.mouse.y) > kSaverMouseSlack) { Log(L"screensaver: pointer %d,%d -> %d,%d", g_saver.mouse.x, g_saver.mouse.y, p.x, p.y); SaverQuit(L"mouse move"); }
        }
        return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: case WM_KEYDOWN: case WM_SYSKEYDOWN:
        SaverQuit(L"input");
        return 0;
    case WM_ACTIVATEAPP:
        // (not in the first second: a start without the foreground, e.g. from a script, loses it at once)
        // (nor while the displays change: SaverDisplaysSettled looks then)
        if (!wp && !g_saver.arranging && !g_saver.settling && GetTickCount64() - g_saver.startedAt > 1000) SaverQuit(L"deactivation");
        break;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_SCREENSAVE || (wp & 0xFFF0) == SC_MONITORPOWER) return 0;   // already the saver
        break;
    case WM_CLOSE:
        if (g_saver.preview) break;   // Screen Saver Settings closing it, and waiting for this process to end
        SaverQuit(L"WM_CLOSE");
        return 0;
    case WM_DESTROY:
        if (g_saver.preview) PostQuitMessage(0);   // the preview goes when Screen Saver Settings closes it
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// /c: the screensaver uses the clock's own settings, so open its settings window.
int SaverConfigure() {
    if (HWND other = FindWindowW(kCtlClass, nullptr)) {
        AllowSetForegroundWindow(ASFW_ANY);
        PostMessageW(other, WM_APP_SETTINGS, 0, 0);
        return 0;
    }
    MessageBoxW(nullptr, L"The screensaver shows the clock with Overlook's own settings.\n\n"
                         L"Start Overlook and open Settings from its tray icon to change them.",
                L"Overlook screensaver", MB_ICONINFORMATION);
    return 0;
}

}  // namespace app

// mode: 's' (run) or 'p' (preview inside `parent`).
int RunScreensaver(wchar_t mode, HWND parent) {
    if (mode == 'p' && !IsWindow(parent)) return 1;
    g_saver.preview = mode == 'p';
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_s = LoadSettingsAtStart();
    g_logEnabled = g_s.log;
    g_logPrivate = g_s.logPrivate;
    Log(L"screensaver: %s", g_saver.preview ? L"preview" : L"start");
    if (!g_r.Init()) return 1;

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.hInstance = g_inst;
    wc.lpfnWndProc = SaverProc;
    wc.lpszClassName = kSaverClass;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.hCursor = g_saver.preview ? LoadCursorW(nullptr, IDC_ARROW) : nullptr;
    RegisterClassExW(&wc);

    if (g_saver.preview) {
        // The little monitor in Screen Saver Settings: the primary monitor's clock, scaled to its width.
        RECT rc; GetClientRect(parent, &rc);
        HWND hwnd = CreateWindowExW(0, kSaverClass, L"Overlook", WS_CHILD | WS_VISIBLE, 0, 0, rc.right, rc.bottom,
                                    parent, nullptr, g_inst, nullptr);
        if (!hwnd) return 1;
        g_saver.ctl = hwnd;
        g_saver.windows.push_back(hwnd);
        const auto wanted = WantedClocks(true);
        MonitorInfo mon;
        Settings s = g_s;
        for (const Wanted& w : wanted) if (w.mon.primary) { mon = w.mon; s = w.s; }
        if (!mon.handle && !wanted.empty()) { mon = wanted.front().mon; s = wanted.front().s; }
        const int monW = std::max(1L, mon.rc.right - mon.rc.left);
        mon.dpi = (UINT)std::max(4L, lround((mon.handle ? mon.dpi : 96) * double(rc.right) / monW));
        const RECT realRc = mon.rc, realWork = mon.work;
        mon.rc = rc;
        if (mon.handle) {   // the taskbar keeps a clock in a corner off its edge here too
            auto px = [&](LONG v) { return lround(v * double(rc.right) / monW); };
            mon.work = { rc.left + px(realWork.left - realRc.left), rc.top + px(realWork.top - realRc.top),
                         rc.right - px(realRc.right - realWork.right), rc.bottom - px(realRc.bottom - realWork.bottom) };
        }
        s.transitionMs = 0;
        SaverAddClock(hwnd, mon, s);
        if (mon.handle) {   // the wallpaper as large as it takes to leave no bars, the monitor's middle on the window's
            const int monH = realRc.bottom - realRc.top;
            const double k = std::max(double(rc.right) / monW, double(rc.bottom) / monH);
            SaverBackdrop(*g_saver.clocks.back(), realRc, k, { lround((rc.right - monW * k) / 2), lround((rc.bottom - monH * k) / 2) });
        }
    } else {
        GetCursorPos(&g_saver.mouse);
        g_saver.startedAt = GetTickCount64();
        // Hidden, and there for the whole run, while the monitors' windows may be replaced. Not a message-only
        // window: those get no display changes.
        g_saver.ctl = CreateWindowExW(WS_EX_TOOLWINDOW, kSaverClass, L"Overlook", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, g_inst, nullptr);
        g_saver.virt = VirtualScreen();
        BOOL anim = TRUE;
        g_saver.concealed = !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0) || anim;
        // Asked first: the answer takes a moment, in which the windows and the wallpaper get ready.
        if (g_saver.ctl) SaverWatchMedia(WantedClocks(true));
        if (g_saver.ctl) SaverCover();
        if (g_saver.windows.empty()) return 1;
        SetForegroundWindow(g_saver.windows.front());
        SaverBuildClocks();
        // The line belongs in the first picture: coming later, it would move the centred clock.
        if (g_mediaOn) MediaWaitFirst(kSaverMediaWaitMs);
    }
    SaverRenderAll(false);
    SaverScheduleMinute();
    if (g_s.debugMode && !g_saver.preview)
        SetTimer(g_saver.ctl, kSaverDebugDriftTimer, (UINT)kSaverDebugStepSec * 1000, nullptr);
    if (!g_saver.preview) {
        if (g_saver.concealed) SaverFadeIn(); else SaverTellClock();
        if (g_r.DeviceLost()) SaverRecover();   // (else the windows could stay see-through)
    }
    SaverWeather();
    // The grace WM_ACTIVATEAPP gives a start begins here: getting ready can have taken a second by itself (a large
    // wallpaper, an app slow to say what is playing), and only from now on are messages handled.
    g_saver.startedAt = GetTickCount64();

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    if (g_mediaOn) MediaWatchStop();
    for (auto& c : g_saver.clocks) g_r.ReleaseTarget(c->hwnd);
    for (HWND h : g_saver.windows) if (IsWindow(h)) DestroyWindow(h);
    g_saver.clocks.clear();
    if (!g_saver.preview) SaverTellClock();
    return 0;   // (COM stays up: g_r is released at exit, as with --demo)
}

// The screensaver arguments: /s, /p <hwnd>, /c[:<hwnd>] (any case, '-' for '/', ':' or a space
// before the number). Started as a .scr with none of them = configure. Returns 0 if not one.
wchar_t SaverMode(HWND& parent) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wchar_t mode = 0;
    if (argv && argc >= 2 && (argv[1][0] == L'/' || argv[1][0] == L'-')) {
        const wchar_t k = towlower(argv[1][1]);
        if ((k == L's' || k == L'p' || k == L'c') && (argv[1][2] == 0 || argv[1][2] == L':')) {
            mode = k;
            const wchar_t* num = argv[1][2] == L':' ? argv[1] + 3 : argc >= 3 ? argv[2] : L"";
            parent = (HWND)(ULONG_PTR)_wcstoui64(num, nullptr, 10);
        }
    }
    if (!mode && argc <= 1) {   // a bare .scr launch (double-click, or "Settings" in older dialogs)
        wchar_t path[MAX_PATH] = L"";
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        const size_t n = wcslen(path);
        if (n > 4 && _wcsicmp(path + n - 4, L".scr") == 0) mode = L'c';
    }
    if (argv) LocalFree(argv);
    return mode;
}

