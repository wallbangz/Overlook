// Weather effects on the desktop clocks: which effect each clock shows, and when they pause (displays
// off, battery and energy saver, a window covering the monitor, a screensaver).
#include "app.h"
#include "color.h"
#include "weather.h"
#include "weatherfx.h"
#include "weatherline.h"
#include "settingsui.h"
#include "../res/resource.h"
#include <dwmapi.h>
#include <dxgi.h>
#include <shellapi.h>
#include <cmath>

namespace app {

// ------------------------------------------------------------------ weather effects

// The effect, its style, how much of it (density: 1 = normal), its variants (lightning, icy, fine, hail) and day or
// night, from WeatherEffectsForce or the WMO code. Lightning also needs WeatherEffectsLightning.
void FxKindFor(const Settings& s, const WeatherReading* wr, weatherfx::Params& p) {
    using K = weatherfx::Kind;
    struct Choice { const wchar_t* force; int code; K kind; float density; bool lightning, icy, fine, hail; };
    // Every effect, by its WeatherEffectsForce name and by WMO code. Drizzle (51-57) is light,
    // rain (61-67) and showers (80-82) go light/moderate/heavy by their codes, freezing drizzle
    // and rain (56/57/66/67) are icy, thunderstorms (95-99) are heavy with lightning, 96 and 99 with hail; snow
    // (71/73/75), snow grains (77, fine and light), snow showers (85/86); 1 mainly clear,
    // 2 partly cloudy, 3 overcast; fog and rime fog (45/48); 0 clear sky, with WeatherEffectsSun.
    static const Choice kChoices[] = {
        { L"sun", 0, K::Sun, 1.0f }, { L"moon", -1, K::Sun, 1.0f },   // (-1: no weather code of its own)
        { L"clouds-light", 1, K::Clouds, 0.5f }, { L"clouds", 2, K::Clouds, 1.0f }, { L"clouds-heavy", 3, K::Clouds, 1.6f },
        { L"fog", 45, K::Fog, 1.0f }, { nullptr, 48, K::Fog, 1.3f },
        { nullptr, 51, K::Rain, 0.35f, false, false, true }, { nullptr, 53, K::Rain, 0.5f, false, false, true },
        { nullptr, 55, K::Rain, 0.65f, false, false, true },
        { nullptr, 56, K::Rain, 0.4f, false, true }, { nullptr, 57, K::Rain, 0.65f, false, true },
        { L"rain-light", 61, K::Rain, 0.6f }, { L"rain", 63, K::Rain, 1.0f }, { L"rain-heavy", 65, K::Rain, 1.5f },
        { nullptr, 66, K::Rain, 0.6f, false, true }, { L"sleet", 67, K::Rain, 1.2f, false, true },
        { nullptr, 80, K::Rain, 0.7f }, { nullptr, 81, K::Rain, 1.1f }, { nullptr, 82, K::Rain, 1.6f },
        { L"thunder", 95, K::Rain, 1.5f, true },
        { L"hail", 96, K::Rain, 1.1f, true, false, false, true }, { nullptr, 99, K::Rain, 1.6f, true, false, false, true },
        { L"snow-light", 71, K::Snow, 0.5f }, { L"snow", 73, K::Snow, 1.0f }, { L"snow-heavy", 75, K::Snow, 1.6f },
        { nullptr, 77, K::Snow, 0.4f, false, false, true }, { nullptr, 85, K::Snow, 0.7f }, { nullptr, 86, K::Snow, 1.4f },
    };
    const Choice* pick = nullptr;
    // A forced effect wins over the real weather, but the debug menu's simulated weather wins
    // over a forced effect (it is there to try effects, and is only read in debug mode).
    if (!DebugSimulating())
        for (auto& ch : kChoices)
            if (ch.force && _wcsicmp(s.weatherEffectsForce.c_str(), ch.force) == 0) pick = &ch;
    const bool forced = pick != nullptr;
    if (!pick && wr)
        for (auto& ch : kChoices) if (ch.code == wr->code) pick = &ch;
    p.style = _wcsicmp(s.weatherEffectsStyle.c_str(), L"paper") == 0 ? weatherfx::Style::Paper : weatherfx::Style::Smooth;
    p.isDay = (!wr || DayAt(*wr, ClockNow())) && !(g_s.debugMode && g_s.debugNight);
    if (pick && pick->kind == K::Sun) {
        if (forced) p.isDay = pick->code == 0;   // the sun or the moon was asked for, whatever the hour
        else if (!s.weatherEffectsSun) pick = nullptr;
    }
    if (!pick) { p.kind = K::None; return; }
    p.kind = pick->kind;
    p.density = pick->density;
    p.lightning = pick->lightning && s.weatherEffectsLightning;
    p.flashEvery = (float)s.weatherEffectsLightningEvery;
    p.icy = pick->icy;
    p.fine = pick->fine;
    p.hail = pick->hail;
}

// Effects are DComp animations: while one runs DWM recomposes every vblank, so they stop
// whenever nobody benefits. The power and coverage state below is only kept up to date while
// some clock wants effects (UpdateFxWatch); otherwise it stays at "may run" and costs nothing.
bool g_saverLegacy, g_saverNew;   // GUID_POWER_SAVING_STATUS (battery saver), GUID_ENERGY_SAVER_STATUS (24H2+)
bool g_onBattery, g_hasBattery;   // running on DC power; the PC has a system battery at all
bool g_allCovered;                // a D3D exclusive full-screen app or presentation mode
std::vector<std::wstring> g_coveredMons;   // devices with a maximised or full-screen window over the desktop
// GUID_POWER_SAVING_STATUS, GUID_ENERGY_SAVER_STATUS, GUID_ACDC_POWER_SOURCE (defined here: the SDK
// only declares them, like GUID_CONSOLE_DISPLAY_STATE in main.cpp)
const GUID kPowerSavingStatus = { 0xe00958c0, 0xc213, 0x4ace, { 0xac, 0x77, 0xfe, 0xcc, 0xed, 0x2e, 0xee, 0xa5 } };
const GUID kEnergySaverStatus = { 0x550e8400, 0xe29b, 0x41d4, { 0xa7, 0x16, 0x44, 0x66, 0x55, 0x44, 0x00, 0x00 } };
const GUID kAcDcPowerSource   = { 0x5d3e9a59, 0xe9d5, 0x4b00, { 0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48 } };

bool WindowsAnimates() {   // its Animation effects switch
    BOOL anim = TRUE;
    return !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0) || anim;
}

// nullptr when c's effect may run, else a short reason for the log. The one place that decides.
const wchar_t* const kCovered = L"covered";   // FxBlockedReason's answer for a covered monitor (compared by address)
// ignoreCover: as if no window covered the monitor (UpdateEffects keeps a covered effect, hidden).
const wchar_t* FxBlockedReason(const Clock& c, bool ignoreCover = false) {
    if (Paused()) return L"display off/locked";
    if (g_s.debugMode && g_s.debugIgnorePauses) return nullptr;   // debug menu: watch them behind a maximised window
    if (GetSystemMetrics(SM_REMOTESESSION) && !g_s.weatherEffectsOverRemote)
        return L"remote session";   // every frame would cross the network
    if (!WindowsAnimates()) return L"animations off";
    if (g_saverLegacy || g_saverNew) return L"energy saver";
    if (g_onBattery && g_hasBattery && !g_s.weatherEffectsOnBattery) return L"on battery";
    if (!ignoreCover &&
        (g_allCovered || std::find(g_coveredMons.begin(), g_coveredMons.end(), c.mon.device) != g_coveredMons.end()))
        return kCovered;
    return nullptr;
}

// The city's latest reading, if it is under 2 hours old: an older one no longer says what the sky is
// doing. False if there is none or it is older (wr is then whatever was read).
bool FreshReading(WeatherReading& wr) {
    if (g_s.weatherCity.empty() || !WeatherLatest(g_s.weatherCity, wr)) return false;
    FILETIME now; GetSystemTimeAsFileTime(&now);
    const ULONGLONG n = ((ULONGLONG)now.dwHighDateTime << 32) | now.dwLowDateTime,
                    f = ((ULONGLONG)wr.fetchedUtc.dwHighDateTime << 32) | wr.fetchedUtc.dwLowDateTime;
    return n < f || n - f < 2ull * 3600 * 10000000;   // (one "from the future": the PC's clock was set back)
}

// The reading the effects follow: false if there is none, or it is older than 2 hours (wr is then
// whatever was read). The debug menu's simulated weather counts as a fresh reading.
bool FxReading(WeatherReading& wr) {
    bool have = FreshReading(wr);
    // Debug menu (DebugMode=1 only): a simulated WMO code replaces the reading's and counts as a
    // fresh reading, so it goes through the real mapping (and wins over WeatherEffectsForce).
    const bool dbg = g_s.debugMode;
    if (dbg && g_s.debugWeatherCode >= 0) {
        if (!have) { wr = WeatherReading(); wr.valid = true; }   // no city or a stale one: no real wind or night
        wr.code = g_s.debugWeatherCode;
        have = true;
    }
    return have;
}

// Whether a clock with these settings would show an effect now, whatever pauses it (the cover
// and power watch is only needed then: on a clear day it would wake for every window change).
bool FxWouldShow(const Settings& s) {
    if (!s.weatherEffects) return false;
    WeatherReading wr;
    const bool have = FxReading(wr);
    weatherfx::Params p;
    FxKindFor(s, have ? &wr : nullptr, p);
    return p.kind != weatherfx::Kind::None;
}

// How opaque the clouds of the effect are, on average, over `rc` (screen px on mon), 0..1: 0 without clouds. From how
// clouds.cpp lays them out, not from the picture: they drift, and the text must read whatever is behind it. An
// effect that is only paused counts too, so the text doesn't change each time a window covers the desktop. With Windows'
// animations off there is none to wait for.
double FxCloudsOver(const Settings& s, const MonitorInfo& mon, const RECT& rc) {
    if (!s.weatherEffects || (!WindowsAnimates() && !(g_s.debugMode && g_s.debugIgnorePauses))) return 0;
    WeatherReading wr;
    const bool have = FxReading(wr);
    weatherfx::Params p;
    FxKindFor(s, have ? &wr : nullptr, p);
    if (p.kind != weatherfx::Kind::Clouds && p.kind != weatherfx::Kind::Rain && p.kind != weatherfx::Kind::Snow) return 0;
    if (g_s.debugMode && g_s.debugDensityOn) p.density *= (float)(g_s.debugDensity / 100.0);
    const double h = std::max(1L, mon.rc.bottom - mon.rc.top), top = (rc.top - mon.rc.top) / h, bottom = (rc.bottom - mon.rc.top) / h;
    const double reach = 0.14 + 0.14 * std::clamp((double)p.density, 0.4, 1.6);   // how far down they are thick, of the height
    if (bottom <= top) return 0;
    const double covered = std::clamp((reach - std::max(top, 0.0)) / (bottom - top), 0.0, 1.0);
    return covered * 0.8 * std::min(s.weatherEffectsOpacity / 100.0 * (0.85 + 0.15 * p.density), 0.9);
}

weatherfx::Params FxParamsFor(const Clock& c, bool ignoreCover) {
    weatherfx::Params p;
    const Settings& s = c.s;
    if (!s.weatherEffects || FxBlockedReason(c, ignoreCover)) return p;
    WeatherReading wr;
    const bool have = FxReading(wr);
    const bool dbg = g_s.debugMode;
    FxKindFor(s, have ? &wr : nullptr, p);
    if (p.kind == weatherfx::Kind::None) return p;
    p.width = c.mon.rc.right - c.mon.rc.left;
    p.height = c.mon.rc.bottom - c.mon.rc.top;
    p.dpi = (float)c.mon.dpi;
    p.opacity = (float)(s.weatherEffectsOpacity / 100.0);
    // Light shapes on a dark wallpaper, mid-grey ones on a bright one (overcast, not a storm:
    // the darker tone is for rain and thunder), tinted like the text.
    WallpaperSample ws;
    const RECT top{ c.mon.rc.left, c.mon.rc.top, c.mon.rc.right, c.mon.rc.top + p.height / 2 };
    p.color = RGB(0xF2, 0xF5, 0xFA);
    if (SampleWallpaper(c.mon.rc, top, ws))
        p.color = TintColor(ws.lightness > 60 ? RGB(0x6B, 0x72, 0x80) : p.color, ws, 0.35);
    if (have && wr.hasWind) {   // the wind blows FROM windDir (0 = north): rain drifts the other way
        const double kmh = wr.fahrenheit ? wr.windSpeed * 1.609 : wr.windSpeed;
        p.windVx = (float)std::clamp(-std::sin(wr.windDir * 3.14159265 / 180) * kmh * 6.0, -400.0, 400.0);
        p.windVx = std::round(p.windVx / 20) * 20;   // in steps, so a small change doesn't rebuild the scene
    }
    if (dbg) {
        if (g_s.debugWindOn) {   // km/h toward the right: the same conversion and steps as above
            p.windVx = (float)std::clamp(g_s.debugWind * 6.0, -400.0, 400.0);
            p.windVx = std::round(p.windVx / 20) * 20;
        }
        if (g_s.debugDensityOn) p.density *= (float)(g_s.debugDensity / 100.0);
    }
    if (p.kind == weatherfx::Kind::Sun) {   // the same in any wind: don't rebuild it
        p.windVx = 0; p.density = 1;
        const Place place = PlaceOf(s);
        p.left = place.right && !place.bottom;   // away from the clock
        // The moon as it is now, in steps of about a day.
        if (!p.isDay) {
            p.south = have && wr.latitude < 0;
            if (dbg && g_s.debugMoonPhase >= 0) p.moon = MoonSeen(g_s.debugMoonPhase, p.south) / 8.f;
            else p.moon = (float)(std::lround(MoonPhase(ClockNow(), p.south) * 30) % 30 / 30.0);
        }
    }
    return p;
}

}  // namespace app

using namespace app;

// The graphics cards and their drivers' versions. Rain, snow and hail are drawn on the first one; with none listed, on the CPU.
static std::wstring GraphicsCards() {
    std::wstring out;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return L"  can't be read\r\n";
    ComPtr<IDXGIAdapter1> card;
    for (UINT i = 0; factory->EnumAdapters1(i, card.ReleaseAndGetAddressOf()) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        if (FAILED(card->GetDesc1(&d)) || (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
        out += L"  " + std::wstring(d.Description, wcsnlen(d.Description, ARRAYSIZE(d.Description)));
        LARGE_INTEGER v{};
        if (SUCCEEDED(card->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v))) {
            wchar_t driver[64];
            swprintf_s(driver, L", driver %d.%d.%d.%d", HIWORD(v.HighPart), LOWORD(v.HighPart), HIWORD(v.LowPart), LOWORD(v.LowPart));
            out += driver;
        }
        out += L"\r\n";
    }
    return out.empty() ? L"  none\r\n" : out;
}

// The debug menu's "Copy report": what the effects are doing on this PC, as plain text for a
// GitHub issue. No city, wallpaper, track or path in it (settingsui.h declares it).
std::wstring EffectsReport() {
    std::wstring out;
    wchar_t line[512];
    swprintf_s(line, L"Overlook %hs, weather effects report\r\n", OVERLOOK_VERSION_STR);
    out += line;
    out += L"Windows " + WindowsVersion() + L"\r\n";
    out += L"\r\nMonitors\r\n";
    for (const MonitorInfo& m : EnumMonitors()) {
        DEVMODEW dm{}; dm.dmSize = sizeof(dm);
        const DWORD hz = EnumDisplaySettingsW(m.device.c_str(), ENUM_CURRENT_SETTINGS, &dm) ? dm.dmDisplayFrequency : 0;
        swprintf_s(line, L"  %s: %ldx%ld, %u %%, %lu Hz%s\r\n", m.device.c_str(), m.rc.right - m.rc.left,
                   m.rc.bottom - m.rc.top, m.dpi * 100 / 96, hz, m.primary ? L", primary" : L"");
        out += line;
    }
    out += L"\r\nGraphics cards\r\n" + GraphicsCards();
    out += L"\r\nClocks\r\n";
    if (g_clocks.empty()) out += L"  none shown\r\n";
    for (auto& c : g_clocks) {
        const std::wstring showing = c->fxKey.empty() ? L"none" : c->fxKey;
        const bool paper = _wcsicmp(c->s.weatherEffectsStyle.c_str(), L"paper") == 0;
        swprintf_s(line, L"  %s: effects %s, style %s, sun %s, showing %s%s%s\r\n", c->mon.device.c_str(),
                   c->s.weatherEffects ? L"on" : L"off", paper ? L"paper" : L"smooth", c->s.weatherEffectsSun ? L"on" : L"off",
                   showing.c_str(), c->fxBlocked.empty() ? L"" : L", paused: ", c->fxBlocked.c_str());
        out += line;
    }
    // The real reading: only its code and day/night (the place and temperatures stay out).
    WeatherReading wr;
    const bool fresh = FreshReading(wr);
    if (g_s.weatherCity.empty()) swprintf_s(line, L"\r\nWeather: no city set\r\n");
    else if (fresh) swprintf_s(line, L"\r\nWeather: code %d, %s%s\r\n", wr.code, DayAt(wr, NowUtc()) ? L"day" : L"night",
                               wr.hasWind ? L", wind reported" : L"");
    else swprintf_s(line, L"\r\nWeather: no reading from the last 2 hours\r\n");
    out += line;
    // Appended, not formatted into line[]: the ini value can be up to 511 chars, and swprintf_s ends the process on overflow
    out += L"Show (WeatherEffectsForce): " +
           (g_s.weatherEffectsForce.empty() ? std::wstring(L"the real weather") : g_s.weatherEffectsForce) + L"\r\n";
    out += L"\r\nDebug settings\r\n";
    if (!g_s.debugMode) out += L"  debug mode off\r\n";
    else {
        wchar_t code[16] = L"real weather";
        if (g_s.debugWeatherCode >= 0) swprintf_s(code, L"%d", g_s.debugWeatherCode);
        wchar_t wind[32] = L"real", amount[32] = L"normal";
        if (g_s.debugWindOn) swprintf_s(wind, L"%+.0f km/h", g_s.debugWind);
        if (g_s.debugDensityOn) swprintf_s(amount, L"%.0f %%", g_s.debugDensity);
        wchar_t time[16] = L"real";
        if (const int m = DebugFixedTime(); m >= 0) swprintf_s(time, L"%02d:%02d", m / 60, m % 60);
        swprintf_s(line, L"  effects on every monitor: %s\r\n  simulated weather: %s\r\n  wind: %s\r\n  amount: %s\r\n"
                         L"  night: %s\r\n  ignore pauses: %s\r\n  time: %s\r\n"
                         L"  full weather line: %s\r\n  moon phase: %s\r\n",
                   g_s.debugEffectsEverywhere ? L"on" : L"off", code, wind, amount, g_s.debugNight ? L"on" : L"off",
                   g_s.debugIgnorePauses ? L"on" : L"off", time,
                   g_s.debugWeatherLine ? L"on" : L"off",
                   g_s.debugMoonPhase >= 0 ? std::to_wstring(g_s.debugMoonPhase).c_str() : L"real");
        out += line;
    }
    swprintf_s(line, L"Effects on battery: %s\r\n", g_s.weatherEffectsOnBattery ? L"on" : L"off");
    out += line;
    swprintf_s(line, L"Effects over Remote Desktop: %s\r\n", g_s.weatherEffectsOverRemote ? L"on" : L"off");
    out += line;
    return out;
}

namespace app {

// Builds, swaps or removes each clock's effect when what it should show has changed.
void UpdateEffects() {
    bool changed = false;
    for (auto& c : g_clocks) {
        if (!c->hwnd) continue;
        const wchar_t* why = c->s.weatherEffects ? FxBlockedReason(*c) : nullptr;
        if (c->fxBlocked != (why ? why : L"")) {
            if (why) Log(L"effects %s: paused (%s)", c->mon.device.c_str(), why);
            else Log(L"effects %s: resumed (was %s)", c->mon.device.c_str(), c->fxBlocked.c_str());
            c->fxBlocked = why ? why : L"";
        }
        // Merely covered (a maximised window, say): the effect is taken out of the window's tree,
        // so DWM stops drawing it, but kept, instead of freeing it and building it again (over a
        // thousand objects and its tiles redrawn) at every maximise and restore.
        const bool coverOnly = why == kCovered;
        const weatherfx::Params p = FxParamsFor(*c, coverOnly);
        // (Describe leaves out day/night and the moon: added here so a change at dusk, or Pretend it's night, rebuilds)
        std::wstring key = p.kind == weatherfx::Kind::None ? L"none" : weatherfx::Describe(p) + (p.isDay ? L"" : L" night");
        if (p.kind == weatherfx::Kind::Sun && !p.isDay) key += L" moon " + std::to_wstring(std::lround(p.moon * 100)) + (p.south ? L"% south" : L"%");
        if (coverOnly != c->fxHidden) {
            g_r.SetFxShown(c->hwnd, !coverOnly, key == c->fxKey ? 0.6 : 0);
            c->fxHidden = coverOnly;
        }
        if (key == c->fxKey) continue;
        if (coverOnly) {   // something else changed meanwhile: free it, and build afresh when uncovered
            if (!c->fxKey.empty()) { weatherfx::Clear(g_r, c->hwnd); c->fxKey.clear(); changed = true; }
            continue;
        }
        if (!weatherfx::Ready(p)) continue;   // its clouds are being painted: what shows stays until WM_APP_PAINTED
        if (!why) Log(L"effects %s: %s", c->mon.device.c_str(), key.c_str());
        if (p.kind == weatherfx::Kind::None) weatherfx::Clear(g_r, c->hwnd);
        else if (!weatherfx::Show(g_r, c->hwnd, p)) Log(L"effects %s: failed", c->mon.device.c_str());
        c->fxKey = key;
        changed = true;
    }
    weatherfx::DropUnused();
    // Drawing the tiles takes pages the effect no longer needs (DWM holds the surfaces): hand
    // them back, as RenderAll does after a frame, also when a pause ends outside RenderAll.
    if (changed && !AnyAnimating()) TrimMemory();
}

// ------------------------------------------------------------------ when effects pause

// Coverage: a maximised or full-screen window of another app over a monitor hides its desktop.
// Watched with out-of-context window events (no DLL injection) only while some clock wants
// effects: foreground changes and minimise/restore system-wide, but moves and resizes only on the
// foreground window's thread, since location changes everywhere (the mouse cursor, carets, every
// other app's windows) would wake us all the time. A burst (a drag) is debounced.
bool g_fxWatching;
HWINEVENTHOOK g_fxFgHook, g_fxMinHook, g_fxLocHook;
DWORD g_fxLocTid;
HPOWERNOTIFY g_fxPower[3];
const UINT kScreensaverPollMs = 2000;
bool g_screensaverSeen;
HANDLE g_saverEvent, g_saverWait;

// w is a visible, maximised or full-screen window of another app: device = the monitor it hides.
bool CoversMonitor(HWND w, std::wstring& device) {
    if (!IsWindowVisible(w) || IsIconic(w)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == GetCurrentProcessId()) return false;
    wchar_t cls[64] = L"";
    GetClassNameW(w, cls, 64);
    // Click-through overlays (game bars, GPU overlays) and tool windows don't hide anything, except
    // Overlook's own screensaver (a tool window, so it stays off the taskbar).
    if (wcscmp(cls, kSaverClass) != 0 && (GetWindowLongPtrW(w, GWL_EXSTYLE) & (WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW)))
        return false;
    if (wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) return false;
    DWORD cloaked = 0;   // UWP frames of suspended apps, windows on other virtual desktops
    if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    const HMONITOR m = MonitorFromWindow(w, MONITOR_DEFAULTTONULL);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    RECT r;
    if (!m || !GetMonitorInfoW(m, &mi) || !GetWindowRect(w, &r)) return false;
    auto contains = [&](const RECT& in) {
        return r.left <= in.left && r.top <= in.top && r.right >= in.right && r.bottom >= in.bottom;
    };
    if (!contains(mi.rcWork) && !contains(mi.rcMonitor)) return false;
    device = mi.szDevice;
    return true;
}

BOOL CALLBACK CoverEnum(HWND w, LPARAM lp) {
    // Top to bottom. The desktop (Progman, or the WorkerW holding the icons, which Win+D raises
    // above everything) ends the search: what is below it doesn't hide it.
    wchar_t cls[64] = L"";
    GetClassNameW(w, cls, 64);
    if (IsWindowVisible(w) && (wcscmp(cls, L"Progman") == 0 ||
        (wcscmp(cls, L"WorkerW") == 0 && FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr))))
        return FALSE;
    auto& out = *reinterpret_cast<std::vector<std::wstring>*>(lp);
    std::wstring dev;
    if (CoversMonitor(w, dev) && std::find(out.begin(), out.end(), dev) == out.end()) {
        if (g_logEnabled) {   // which window: a wrong "covered" is otherwise impossible to diagnose
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            wchar_t exe[MAX_PATH] = L"?";
            DWORD n = MAX_PATH;
            if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
                if (!QueryFullProcessImageNameW(h, 0, exe, &n)) wcscpy_s(exe, L"?");
                CloseHandle(h);
            }
            const wchar_t* base = wcsrchr(exe, L'\\');
            RECT r{}; GetWindowRect(w, &r);
            Log(L"cover: %s by %s (%s) %ld,%ld %ldx%ld", dev.c_str(), cls, base ? base + 1 : exe,
                r.left, r.top, r.right - r.left, r.bottom - r.top);
        }
        out.push_back(std::move(dev));
    }
    return TRUE;
}

// Re-reads which monitors are covered; true if that changed.
bool UpdateCoverage() {
    // A screensaver, any screensaver, hides every monitor. One that Windows started runs on its own
    // desktop, where EnumWindows can't see it, and nothing says when it ends: while one runs, look again
    // every few seconds.
    BOOL screensaver = FALSE;
    SystemParametersInfoW(SPI_GETSCREENSAVERRUNNING, 0, &screensaver, 0);
    // (Not while the displays are off or the session locked: Refresh looks again when they come back.)
    if (screensaver && g_ctl && !Paused()) SetTimer(g_ctl, TIMER_COVER, kScreensaverPollMs, nullptr);
    QUERY_USER_NOTIFICATION_STATE q{};
    const bool all = screensaver || (SUCCEEDED(SHQueryUserNotificationState(&q)) &&
                                     (q == QUNS_RUNNING_D3D_FULL_SCREEN || q == QUNS_PRESENTATION_MODE));
    if (!!screensaver != g_screensaverSeen) Log(L"cover: screensaver %s", screensaver ? L"running" : L"ended");
    g_screensaverSeen = screensaver;
    std::vector<std::wstring> mons;
    if (!all) EnumWindows(CoverEnum, reinterpret_cast<LPARAM>(&mons));
    std::sort(mons.begin(), mons.end());
    if (all == g_allCovered && mons == g_coveredMons) return false;
    g_allCovered = all;
    g_coveredMons = std::move(mons);
    return true;
}

void CALLBACK FxWindowEvent(HWINEVENTHOOK, DWORD ev, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD);

// Moves the location hook to the foreground window's thread (a maximise, F11, a drag).
void WatchForeground(HWND fg) {
    DWORD pid = 0;
    const DWORD tid = fg ? GetWindowThreadProcessId(fg, &pid) : 0;
    if (g_fxLocHook && tid == g_fxLocTid) return;
    if (g_fxLocHook) UnhookWinEvent(g_fxLocHook);
    g_fxLocHook = nullptr;
    g_fxLocTid = 0;
    if (!tid || pid == GetCurrentProcessId()) return;
    g_fxLocHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, FxWindowEvent,
                                  pid, tid, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    g_fxLocTid = tid;
}

void CALLBACK FxWindowEvent(HWINEVENTHOOK, DWORD ev, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd || !g_ctl) return;
    if (ev == EVENT_OBJECT_LOCATIONCHANGE && GetAncestor(hwnd, GA_ROOT) != hwnd) return;   // top-level windows only
    if (ev == EVENT_SYSTEM_FOREGROUND) WatchForeground(hwnd);
    // Each event of a burst pushes it back. Overlook's own screensaver fades in over the desktop: the effects
    // stay until it covers them (it also says when, with kSaverEventName).
    wchar_t cls[32] = L"";
    const bool saver = ev == EVENT_SYSTEM_FOREGROUND && GetClassNameW(hwnd, cls, 32) && wcscmp(cls, kSaverClass) == 0;
    SetTimer(g_ctl, TIMER_COVER, saver ? 2 * kSaverFadeMs : kCoverDebounceMs, nullptr);
}

void ReadPowerStatus() {
    SYSTEM_POWER_STATUS ps{};
    if (!GetSystemPowerStatus(&ps)) return;
    g_hasBattery = ps.BatteryFlag != 128 && ps.BatteryFlag != 255;   // 128 no system battery, 255 unknown
    g_onBattery = ps.ACLineStatus == 0;
}

// Starts or stops watching windows and power as some shown clock wants effects, or none does.
void StopFxWatch() {
    if (!g_fxWatching) return;
    g_fxWatching = false;
    for (HWINEVENTHOOK* h : { &g_fxFgHook, &g_fxMinHook, &g_fxLocHook })
        if (*h) { UnhookWinEvent(*h); *h = nullptr; }
    g_fxLocTid = 0;
    for (HPOWERNOTIFY& n : g_fxPower)
        if (n) { UnregisterPowerSettingNotification(n); n = nullptr; }
    if (g_ctl) KillTimer(g_ctl, TIMER_COVER);
    if (g_saverWait) { UnregisterWaitEx(g_saverWait, INVALID_HANDLE_VALUE); g_saverWait = nullptr; }
    g_saverLegacy = g_saverNew = g_onBattery = g_allCovered = g_screensaverSeen = false;   // unknown again: nothing blocks
    g_coveredMons.clear();
    Log(L"effects: stopped watching");
}

void UpdateFxWatch() {
    bool want = false;
    for (const Wanted& w : WantedClocks()) want = want || FxWouldShow(w.s);
    if (!want) { StopFxWatch(); return; }
    if (g_fxWatching) {
        UpdateCoverage();   // monitors may have come, gone or moved (RenderAll follows in Refresh)
        return;
    }
    g_fxWatching = true;
    const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    g_fxFgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, FxWindowEvent,
                                 0, 0, flags);
    g_fxMinHook = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, FxWindowEvent,
                                  0, 0, flags);
    WatchForeground(GetForegroundWindow());
    if (!g_saverEvent) g_saverEvent = CreateEventW(nullptr, FALSE, FALSE, kSaverEventName);   // auto-reset
    if (g_saverEvent)
        RegisterWaitForSingleObject(&g_saverWait, g_saverEvent, [](void*, BOOLEAN) {
            if (g_ctl) PostMessageW(g_ctl, WM_APP_COVER, 0, 0);
        }, nullptr, INFINITE, WT_EXECUTEDEFAULT);
    // Read the state now, so effects don't start only to stop when the first notifications
    // (sent on registering) arrive. Before 24H2 the energy-saver registration has nothing to report.
    SYSTEM_POWER_STATUS ps{};
    g_saverLegacy = GetSystemPowerStatus(&ps) && ps.SystemStatusFlag == 1;   // battery saver on
    ReadPowerStatus();
    const GUID* guids[3] = { &kPowerSavingStatus, &kEnergySaverStatus, &kAcDcPowerSource };
    for (int i = 0; i < 3; ++i)
        g_fxPower[i] = RegisterPowerSettingNotification(g_ctl, guids[i], DEVICE_NOTIFY_WINDOW_HANDLE);
    UpdateCoverage();
    Log(L"effects: watching windows and power (hooks %s, battery %s)", g_fxFgHook && g_fxMinHook ? L"ok" : L"failed",
        g_hasBattery ? L"yes" : L"none");
}

// A power setting the effects depend on (WM_POWERBROADCAST); false if it isn't one.
bool FxPowerChanged(const POWERBROADCAST_SETTING& p) {
    if (p.DataLength < sizeof(DWORD)) return false;
    const DWORD v = *reinterpret_cast<const DWORD*>(p.Data);
    if (p.PowerSetting == kPowerSavingStatus) g_saverLegacy = v != 0;
    else if (p.PowerSetting == kEnergySaverStatus) g_saverNew = v != 0;   // ENERGY_SAVER_STANDARD or _HIGH_SAVINGS
    else if (p.PowerSetting == kAcDcPowerSource) { ReadPowerStatus(); g_onBattery = v != 0; }   // 1 battery, 2 a UPS during a power cut (on mains power it is 0)
    else return false;
    return true;
}

}  // namespace app
