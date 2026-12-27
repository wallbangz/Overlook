#pragma once
// What the parts of the app (main.cpp, tools.cpp ...) share: the clock windows, their frames and the
// globals they all use. main.cpp owns these; the definitions are there.
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>
#include "settings.h"
#include "desktop.h"
#include "render.h"
#include "wallpaper.h"
#include "weatherfx.h"
#include "settingswindow.h"

struct WeatherReading;   // weather.h

namespace app {

const wchar_t kCtlClass[]   = L"OverlookController";
const wchar_t kClockClass[] = L"OverlookClock";
const wchar_t kSaverClass[] = L"OverlookSaver";   // the screensaver's windows (Overlook.scr)
// Overlook.scr sets this event as it starts and ends: an idle start comes without a foreground change,
// and on its own desktop the screensaver can't find the clock's window to post to it.
const wchar_t kSaverEventName[] = L"Local\\Overlook.Screensaver";
const UINT kSaverFadeMs = 600;   // its windows fade in over the desktop

// On the controller window (g_ctl).
enum : UINT_PTR { TIMER_MINUTE = 1, TIMER_RELOAD, TIMER_REFRESH, TIMER_ATTACH, TIMER_HEALTH, TIMER_WALLPAPER,
                  TIMER_WEATHER, TIMER_MEDIA, TIMER_COVER, TIMER_UPDATE, TIMER_FORCED, TIMER_PLAY };
enum : UINT { WM_APP_TRAY = WM_APP + 1, WM_APP_RELOAD, WM_APP_REATTACH, WM_APP_WEATHER, WM_APP_MEDIA, WM_APP_SETTINGS,
              WM_APP_UPDATE, WM_APP_COVER, WM_APP_WALLPAPER, WM_APP_PAINTED };

// What is on screen (or, during a transition, what we are moving to).
struct Shown {
    FrameLayout lay;          // kept so this frame can be re-drawn piecewise for the next transition
    ComPtr<ID2D1Bitmap1> bmp;
    RECT rc{};                // screen px of the frame
    RECT win{};               // window rect it was shown in (its monitor)
    HWND hwnd = nullptr;
    COLORREF color = 0;
    bool dark = false;
    std::wstring key;         // date|colour|time: what the frame says
    std::wstring dateKey;     // date|colour: if equal in both frames, the date pixels are identical on screen
    std::wstring weatherKey;  // weather line|colour: same idea for the weather line
    std::wstring mediaKey;    // now-playing line|colour
};

// One clock per monitor: its own window (a child of the desktop), settings and frame.
struct Clock {
    MonitorInfo mon;
    Settings s;               // [Clock] plus the [Monitor ...] sections that name this monitor
    HWND hwnd = nullptr;
    RECT winRc{};             // the window's rect, screen px (its whole monitor)
    Shown cur;
    bool animating = false;
    int darkState = -1;       // auto-contrast choice so far (-1 none, 0 light, 1 dark text), for hysteresis
    // Screensaver only: the backdrop is the monitor's wallpaper, darkened by wallDim (0..1). The wallpaper
    // lives in the monitor's real rect; in the preview that rect is drawn wallK times its size, its top left
    // corner at wallShift, inside mon.rc (the preview's client area).
    bool wall = false;
    WallpaperInfo wallScene;   // what was drawn (the colour is sampled from this, not the current wallpaper)
    double wallDim = 0, wallK = 1;
    POINT wallShift{};
    RECT wallRc{};
    std::wstring fxKey;      // weatherfx::Describe of the effect shown ("" = none built yet)
    bool fxHidden = false;   // its effect layer is out of the tree while a window covers the monitor
    std::wstring fxBlocked;   // why its effect is paused ("" = it may run), for the log
};

// A monitor that should show a clock, with its settings.
struct Wanted { MonitorInfo mon; Settings s; std::wstring id; bool trayHidden = false; };

// What a frame says, for the log (and, built from it, its keys).
struct FrameText {
    std::wstring date, time, weather, media;
    bool night = false, mediaPaused = false;
};

const UINT_PTR kAnimTimer = 1;   // set on a clock's own window while its transition runs

// A transition's layers, as StartTransition builds them. --demo: StartTransition hands its layers here
// instead of to the compositor.
struct Capture {
    std::vector<ClockRenderer::AnimLayer> layers;
    std::vector<ComPtr<ID2D1Bitmap1>> keep;
    double seconds = 0, alpha = 1;
};

extern HINSTANCE g_inst;
extern HWND g_ctl;            // the controller window: timers, tray, app messages
extern HWND g_clockParent;    // the desktop window the clocks are children of
extern HWND g_insertAfter;    // sibling the first clock sits directly below (DefView), or HWND_TOP
extern std::vector<std::unique_ptr<Clock>> g_clocks;   // in z-order: the first sits directly below the icons
extern ULONGLONG g_wallChangeAt;   // GetTickCount64() of the wallpaper change being followed, 0 = none
extern Settings g_s;          // [Clock]: app-wide keys and the defaults for every monitor
extern ClockRenderer g_r;
extern double g_fadeMs;       // > 0: the duration of the transitions being started
extern Capture* g_capture;    // set: StartTransition captures into it instead of animating
extern bool g_mediaOn;        // the media watcher runs (some shown clock has NowPlaying=1)

std::wstring FormatTime(const SYSTEMTIME& t, const Settings& s);
std::wstring FormatDate(const SYSTEMTIME& t, const Settings& s);
std::vector<Wanted> WantedClocks(bool includeHidden = false);
Clock* ClockFor(HWND hwnd);   // the clock with that window, or nullptr
HWND SlotAbove(size_t i);     // the window clock i sits directly below

bool Paused();                // every display off, or the session locked: nothing is visible
bool AnyAnimating();          // a clock's transition is running
void TrimMemory();            // hand the working set's pages back (idle until the next frame)
bool DebugSimulating();       // the debug menu's Simulate weather is on
int DebugFixedTime();         // the debug menu's Fixed time, minutes after midnight; -1 = off
// Now as the desktop clocks show it, UTC FILETIME ticks (and local): with the debug menu's Fixed time, that time today.
ULONGLONG ClockNow(SYSTEMTIME* local = nullptr);
std::wstring WindowsVersion();   // "major.minor.build.UBR", as winver shows it

// fxwatch.cpp: the weather effects, and pausing them when nobody would see them.
extern bool g_fxWatching;     // the coverage and power watch is on (some clock wants effects)
const UINT kCoverDebounceMs = 250;
void UpdateEffects();         // builds, swaps or removes each clock's effect as needed
void FxKindFor(const Settings& s, const WeatherReading* wr, weatherfx::Params& p);   // wr: null = no fresh reading
weatherfx::Params FxParamsFor(const Clock& c, bool ignoreCover = false);
double FxCloudsOver(const Settings& s, const MonitorInfo& mon, const RECT& rc);   // how opaque the effect's clouds are there, 0..1
void UpdateFxWatch();         // starts or stops the watch as the clocks' settings want
void StopFxWatch();
bool UpdateCoverage();        // re-checks which monitors are covered; true if that changed
bool FxPowerChanged(const POWERBROADCAST_SETTING& p);   // true if it was one of ours and changed

// desktopwatch.cpp: Explorer's window events on the desktop, to keep the clocks in their slot and to
// notice a new wallpaper layer.
void HookDesktop();
void UnhookDesktop();
bool StartTransition(Clock& c, const Shown& from);
void StopAnimation(Clock& c);
bool ShowSingle(const Clock& c);   // c.cur, on its own (no transition)
double FadeMs(const Settings& s);   // the transitions' length now
bool IsNight(const SYSTEMTIME& now, ULONGLONG nowUtc, const Settings& s);   // the same moment, local and UTC: after sunset, or in the NightStart..NightEnd span
std::wstring MediaText(const Settings& s, bool* paused);   // the now-playing line ("" = none)
// The desktop clock's frame for settings `s0` on `mon`, laid out, placed and coloured, not yet drawn.
bool BuildDesktopFrame(const Settings& s0, const MonitorInfo& mon, HWND hwnd, int& darkState, Shown& f, FrameText& tx);

// The length VerticalPosition is a percentage of: the monitor's shorter side. That is its height on a
// landscape screen, and its width on a portrait one, so the clock sits as far from the top as on a
// landscape screen of the same size instead of almost twice as far down.
inline int PositionBase(int monW, int monH) { return std::min(monW, monH); }
// The widest line, in DIPs, that stays on a monitor `offset` DIPs off its centre, with 24 to spare at the edge (PrepareFitted's room).
inline float LineRoom(const RECT& mon, double dpi, double offset) {
    return (float)std::max(1.0, (mon.right - mon.left) * 96.0 / dpi - 2 * std::fabs(offset) - 2 * 24);
}

// How far a clock in a corner keeps from each edge of the monitor, px: a part of its shorter side, a little less from
// the taskbar, and on the left enough for the first column of desktop icons (80 DIPs, unless that is a lot of a small
// screen). work: the monitor without the taskbar (empty: neither it nor icons are there, as in the screensaver).
inline int CornerMargin(const RECT& mon) {
    return (int)std::lround(PositionBase(mon.right - mon.left, mon.bottom - mon.top) * 0.06);
}
inline RECT CornerInsets(const RECT& mon, const RECT& work, double dpi) {
    const LONG m = CornerMargin(mon);
    if (IsRectEmpty(&work)) return { m, m, m, m };
    const LONG icons = std::min(std::lround(80 * dpi / 96), std::lround(m * 1.575));
    auto inset = [m](LONG bar) { return std::max(m, bar + m * 3 / 4); };
    return { std::max(inset(work.left - mon.left), work.left - mon.left + icons), inset(work.top - mon.top),
             inset(mon.right - work.right), inset(mon.bottom - work.bottom) };
}
// The width that leaves for the lines, DIPs (PrepareFitted's room).
inline float CornerRoom(const RECT& mon, const RECT& work, double dpi) {
    const RECT in = CornerInsets(mon, work, dpi);
    return (float)((mon.right - mon.left - in.left - in.right) * 96.0 / dpi);
}

// The room for the lines of a clock with settings `s` on `mon`, `offset` DIPs off the centre.
inline float RoomFor(const MonitorInfo& mon, const Settings& s, double offset) {
    return PlaceOf(s).corner ? CornerRoom(mon.rc, mon.work, mon.dpi) : LineRoom(mon.rc, mon.dpi, offset);
}

// Where the desktop clock's bitmap goes on a monitor, screen px. Its anchor's place there, moved sideways by
// HorizontalOffset: the lines' centre on the monitor's, with the middle of the date and time at VerticalPosition or
// (Position=centre) the middle of all lines at the monitor's; in a corner, the lines' outer edge and their top or bottom at the insets.
inline POINT DesktopPos(const RECT& mon, const RECT& work, double dpi, const Settings& s, const ClockGeometry& g) {
    const int monW = mon.right - mon.left, monH = mon.bottom - mon.top;
    const Place place = PlaceOf(s);
    const double nudge = s.horizontalOffset * dpi / 96.0;
    if (!place.corner)
        return { mon.left + (LONG)std::lround(monW / 2.0 + nudge) - g.anchorX,
                 mon.top + (place.centre ? (LONG)std::lround(monH / 2.0) - g.middleY
                                         : (LONG)std::lround(PositionBase(monW, monH) * s.verticalPos / 100.0) - g.anchorY) };
    const RECT in = CornerInsets(mon, work, dpi);
    const LONG x = (place.right ? mon.right - in.right : mon.left + in.left) + (LONG)std::lround(nudge) - g.anchorX;
    const LONG lo = mon.left - g.lines.left, hi = mon.right - g.lines.right;   // (a nudge made for the centre stays on the screen)
    return { lo <= hi ? std::clamp(x, lo, hi) : x, (place.bottom ? mon.bottom - in.bottom : mon.top + in.top) - g.anchorY };
}

// The text colour over the wallpaper, and the legibility boost (main.cpp has the details).
void ChooseColour(const Settings& s, const MonitorInfo& mon, const RECT& ink, int& darkState, COLORREF& color, bool& dark,
                  double dim = 0, const WallpaperInfo* scene = nullptr);
struct Legibility {
    double need = 0;      // how much help the text needs, 0..1: how much stronger the shadow gets
    double back = -1;     // the tenth of the wallpaper that clashes most with the text, clouds included, as a grey (GreyOf); -1 = not known
};
void ApplyLegibility(const Settings& s, const Legibility& leg, FrameLayout& f);
Legibility LegibleChoice(const Settings& s, const WallpaperSample& ws, COLORREF& color, bool& dark, double clouds = 0);
Legibility LegibilityAt(const Settings& s, const MonitorInfo& mon, const FrameLayout& lay, POINT pos, COLORREF& color, bool& dark);
Legibility LegibilityOver(const Settings& s, const MonitorInfo& mon, const RECT& rc, COLORREF& color, bool& dark, double dim = 0,
                          const WallpaperInfo* scene = nullptr);
// For the settings window: whether a desktop clock's frame is faint at its opacity (out.faintClock, faintLines), and from
// which value on it is easy to read (out.clearClock, clearLines).
void JudgeOpacity(const Settings& s, const MonitorInfo& mon, const Shown& f, SettingsPreview& out);

// screensaver.cpp: the settings window's live preview (the clock, or the screensaver, over the
// monitor's wallpaper), and its --settings-shot stand-in with made-up content.
bool PreviewForSettings(HMONITOR h, bool saver, UINT pw, UINT ph, SettingsPreview& out);
void PreviewRelease();
extern RECT g_previewRc;     // the monitor the live preview shows (empty: no preview)
extern ClockRenderer* g_shotRenderer;
extern std::wstring g_shotWallpaper;
bool PreviewForShot(HMONITOR h, bool saver, UINT pw, UINT ph, SettingsPreview& out);
int SaverConfigure();   // /c: the screensaver's settings

}  // namespace app

// The command-line tools (tools.cpp).
int RunPreview(std::wstring dir, const std::wstring& wallpaperOverride);
int RunDemo(std::wstring dir, const std::wstring& darkBg, const std::wstring& lightBg);

// The screensaver (screensaver.cpp): its arguments (0 = not a screensaver run), and running it.
wchar_t SaverMode(HWND& parent);
int RunScreensaver(wchar_t mode, HWND parent);
