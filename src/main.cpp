// Overlook — a living clock for the Windows 11 desktop.
#include <windows.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <string>
#include <cmath>
#include <algorithm>
#include <vector>
#include <memory>
#include "app.h"
#include "roll.h"
#include "settings.h"
#include "strutil.h"
#include "desktop.h"
#include "render.h"
#include "wallpaper.h"
#include "color.h"
#include "weather.h"
#include "weatherline.h"
#include "selftest.h"
#include "media.h"
#include "icons.h"
#include "settingswindow.h"
#include "inifile.h"
#include "newsettings.h"
#include "weatherfx.h"
#include "../res/resource.h"
#include "update.h"

using namespace app;   // (for the code outside the namespace: the screensaver's entry points, wWinMain)

namespace app {

const wchar_t kMutexName[]  = L"Local\\Overlook-7f3c2a1e";

const UINT kWeatherEveryMs = 30 * 60 * 1000;
// Update check: the first look a short while after start, then an hourly look at whether a day has passed.
const UINT kUpdateFirstMs = 2 * 60 * 1000, kUpdateEveryMs = 60 * 60 * 1000;
enum : UINT { ID_SETTINGS = 100, ID_EXIT, ID_HIDE, ID_WEATHER_NOW, ID_UPDATE, ID_FORCED, ID_MONITOR = 200, ID_PROFILE = 400 };

HINSTANCE g_inst;
HWND g_ctl;
HWND g_clockParent;     // the desktop window the clocks are children of
HWND g_insertAfter;     // sibling the first clock sits directly below (DefView), or HWND_TOP
Settings g_s;           // [Clock]: app-wide keys and the defaults for every monitor
ClockRenderer g_r;
UINT g_msgTaskbarCreated;
bool g_trayAdded;
HICON g_trayIcon;
FILETIME g_iniTime;
UINT g_iniRetryMs;        // > 0: Overlook.ini couldn't be read; the wait before the next try
int g_attachFailures;
UINT g_styleGen;          // bumped on every settings load: part of each frame's key

// Paused while every display is off or the session is locked: nothing is visible, so the
// minute timer stops and anything that changed is drawn once on the way back.
bool g_displayOff, g_locked, g_weatherDue;

// Wallpaper changes: Windows crossfades a new wallpaper in over about 1.2 s from the moment its
// new wallpaper layer (WorkerW) appears. The clock starts its colour fade as soon as Windows
// reports the new image and times it to end with Windows' fade.
const ULONGLONG kWallpaperFadeMs = 1200;
ULONGLONG g_wallChangeAt;               // GetTickCount64() of the change being followed, 0 = none
const LPARAM kWallpaperSignal = 1;      // RefreshWallpaper tag: asked for on a sign the wallpaper changed
const DWORD kWallpaperWaitMs = 1500;    // the most a first frame waits for the wallpaper worker
double g_fadeMs;                        // > 0: the duration of the transitions being started
double FadeMs(const Settings& s) { return g_fadeMs > 0 ? g_fadeMs : s.transitionMs; }
HPOWERNOTIFY g_powerNotify;
// In a Remote Desktop session the console displays are not what the user sees (they are usually
// off while someone is connected), so their state is ignored there.
bool Paused() { return (g_displayOff && !GetSystemMetrics(SM_REMOTESESSION)) || g_locked; }
bool g_pausedNow;   // Paused() when SetPaused last acted on it
// GUID_CONSOLE_DISPLAY_STATE (all console displays: 0 off, 1 on, 2 dimmed)
const GUID kConsoleDisplayState = { 0x6fe69556, 0x704a, 0x47a0, { 0x8f, 0x24, 0xc2, 0x8d, 0x93, 0x6f, 0xda, 0x47 } };

// ------------------------------------------------------------------ helpers

FILETIME IniWriteTime() {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    GetFileAttributesExW(IniPath().c_str(), GetFileExInfoStandard, &a);
    return a.ftLastWriteTime;
}

bool LightTaskbar() {
    DWORD v = 0, cb = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &cb);
    return v != 0;
}

std::wstring FormatTime(const SYSTEMTIME& t, const Settings& s) {
    int h = t.wHour;
    const wchar_t* suffix = L"";
    if (!s.hour24) {
        suffix = h < 12 ? L" AM" : L" PM";
        h %= 12;
        if (h == 0) h = 12;
    }
    wchar_t buf[32];
    swprintf_s(buf, s.leadingZero ? L"%02d:%02u%s" : L"%d:%02u%s", h, t.wMinute,
               (!s.hour24 && s.showAmPm) ? suffix : L"");
    return buf;
}

std::wstring FormatDate(const SYSTEMTIME& t, const Settings& s) {
    wchar_t buf[256];
    if (!GetDateFormatEx(s.dateLocale.c_str(), 0, &t, s.dateFormat.c_str(), buf, ARRAYSIZE(buf), nullptr) &&
        !GetDateFormatEx(L"en-US", 0, &t, L"dddd, MMMM d", buf, ARRAYSIZE(buf), nullptr))
        return L"";
    return buf;
}

// ------------------------------------------------------------------ weather

int g_weatherFailures;

// Between sunset and sunrise at the weather location (or NightStart..NightEnd without sun times).
bool IsNight(const SYSTEMTIME& now, ULONGLONG nowUtc, const Settings& s) {
    WeatherReading w;
    bool night = false;
    if (!g_s.weatherCity.empty() && WeatherLatest(g_s.weatherCity, w) && SunNight(w, nowUtc, night)) return night;
    const int m = now.wHour * 60 + now.wMinute;
    const int a = ParseHm(s.nightStart), b = ParseHm(s.nightEnd);
    if (a < 0 || b < 0 || a == b) return false;
    return a < b ? (m >= a && m < b) : (m >= a || m < b);
}

// Per-monitor keys that need app-wide work (the media watcher, the air-quality request): wanted
// if any shown clock wants them, whether set in [Clock] or in a [Monitor ...] section.
bool AnyClockWants(bool Settings::* key);
double MaxClockSetting(double Settings::* key);
bool g_airWanted;   // the last weather request asked for air quality

void FetchWeather() {
    if (g_s.weatherCity.empty()) { KillTimer(g_ctl, TIMER_WEATHER); return; }
    WeatherRequest r;
    r.city = g_s.weatherCity;
    r.fahrenheit = g_s.weatherFahrenheit;
    r.rainHours = (int)g_s.rainHours;
    r.airQuality = g_airWanted = AnyClockWants(&Settings::airQuality);
    if (WeatherFetchAsync(g_ctl, WM_APP_WEATHER, r)) Log(L"weather: fetching for '%s'", Private(r.city).c_str());
}

void Refresh(bool animate = false);

// ------------------------------------------------------------------ now playing

bool g_mediaOn;   // the media watcher runs (some shown clock has NowPlaying=1)

void UpdateMediaWatch() {
    MediaSetApps(g_s.nowPlayingApps);
    const bool want = AnyClockWants(&Settings::nowPlaying);
    if (want) {
        const bool was = g_mediaOn;
        g_mediaOn = MediaWatchStart(g_ctl, WM_APP_MEDIA);   // (also when it was on: it may have given up)
        if (!was || !g_mediaOn) Log(L"media: watcher %s", g_mediaOn ? L"started" : L"could not start");
    } else if (!want && g_mediaOn) {
        MediaWatchStop();
        g_mediaOn = false;
        KillTimer(g_ctl, TIMER_MEDIA);
    }
}

// "<note> Title — Artist" (NowPlayingText) while something plays, and for NowPlayingLinger seconds after it pauses
// (*paused is then set: the line is dimmed).
std::wstring MediaText(const Settings& s, bool* paused) {
    NowPlaying np;
    *paused = false;
    if (!g_mediaOn || !s.nowPlaying || !MediaLatest(np) || !np.active) return L"";
    if (!np.playing && GetTickCount64() - np.statusSince >= (ULONGLONG)(s.nowPlayingLinger * 1000.0)) return L"";
    *paused = !np.playing;
    const std::wstring title = CleanTrackTitle(TrackText(np.title)), artist = TrackText(np.artist);   // title without "(feat. ...)" etc.
    if (title.empty()) return L"";
    std::wstring t(1, icon::Music);
    t += kIconGap;
    t += TrackLine(title, artist, s.nowPlayingText);
    return t;
}

// While a track is paused, wake up when its linger time is over (to fade the line out).
void ScheduleMediaLinger() {
    NowPlaying np;
    if (g_mediaOn && MediaLatest(np) && np.active && !np.playing) {
        const ULONGLONG linger = (ULONGLONG)(MaxClockSetting(&Settings::nowPlayingLinger) * 1000.0), gone = GetTickCount64() - np.statusSince;
        if (gone < linger) { SetTimer(g_ctl, TIMER_MEDIA, (UINT)(linger - gone + 50), nullptr); return; }
    }
    KillTimer(g_ctl, TIMER_MEDIA);
}

// ------------------------------------------------------------------ update check

// The settings window's "Check for updates" (manual: runs even with CheckForUpdates=0).
void CheckUpdatesNow() {
    if (UpdateCheckAsync(g_ctl, WM_APP_UPDATE, g_s.updateBeta)) Log(L"update: checking");
}

void ScheduleUpdates(UINT firstMs) {
    if (g_s.checkForUpdates) SetTimer(g_ctl, TIMER_UPDATE, firstMs, nullptr);
    else KillTimer(g_ctl, TIMER_UPDATE);
}

void OpenUrl(const std::wstring& url) {
    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ------------------------------------------------------------------ tray

void UpdateTray(bool remove = false) {
    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd = g_ctl;
    nid.uID = 1;
    if (remove || !g_s.trayIcon) {
        if (g_trayAdded) Shell_NotifyIconW(NIM_DELETE, &nid);
        g_trayAdded = false;
        return;
    }
    if (g_trayIcon) DestroyIcon(g_trayIcon);
    int grid = 1;
    const int size = SharedIconSize(16, grid);
    g_trayIcon = g_r.MakeTrayIcon(size, grid, LightTaskbar());
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = g_trayIcon;
    wcscpy_s(nid.szTip, L"Overlook");
    if (g_trayAdded && Shell_NotifyIconW(NIM_MODIFY, &nid)) return;
    if (Shell_NotifyIconW(NIM_ADD, &nid)) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
        g_trayAdded = true;
    }
    Log(L"tray icon %s", g_trayAdded ? L"added" : L"failed");
}

// Monitors listed in the tray menu (Monitor= set), by menu id - ID_MONITOR.
struct TrayMonitor { std::wstring id; bool hidden; bool hiddenInSettings; };
std::vector<TrayMonitor> g_trayMonitors;
std::vector<std::wstring> g_trayProfiles;   // by menu id - ID_PROFILE; empty with only one
struct Wanted;
std::vector<Wanted> WantedClocks(bool includeHidden);
void AppendMonitorItems(HMENU m);
std::wstring ForcedMenuText();

// The tray menu is owner-drawn for roomier rows than the system draws (Windows 11 style: a check column and a
// rounded highlight), in the taskbar's light or dark theme. Items keep their text, so screen readers still read them.
struct TrayMenuLook { HMENU menu = nullptr; UINT dpi = 96; bool light = false; HFONT font = nullptr, icons = nullptr; HBRUSH bg = nullptr; };
TrayMenuLook g_menuLook;
const ULONG_PTR kMenuItem = 1, kMenuSeparator = 2;   // dwItemData of the owner-drawn items

int MenuPx(int dip) { return MulDiv(dip, (int)g_menuLook.dpi, 96); }
COLORREF MenuColor(COLORREF dark, COLORREF light) { return g_menuLook.light ? light : dark; }

bool FontInstalled(const wchar_t* face) {
    LOGFONTW lf{}; lf.lfCharSet = DEFAULT_CHARSET; wcscpy_s(lf.lfFaceName, face);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(dc, &lf, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int { *(bool*)p = true; return 0; },
                        (LPARAM)&found, 0);
    ReleaseDC(nullptr, dc);
    return found;
}

void BeginTrayMenuLook(HMENU m, POINT pt) {
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), MDT_EFFECTIVE_DPI, &dx, &dy);
    g_menuLook.menu = m;
    g_menuLook.dpi = dx;
    g_menuLook.light = LightTaskbar();
    NONCLIENTMETRICSW ncm{ sizeof(ncm) };
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, dx);
    g_menuLook.font = CreateFontIndirectW(&ncm.lfMenuFont);
    LOGFONTW lf{};
    lf.lfHeight = -MenuPx(12);
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, FontInstalled(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
    g_menuLook.icons = CreateFontIndirectW(&lf);
    g_menuLook.bg = CreateSolidBrush(MenuColor(RGB(44, 44, 44), RGB(249, 249, 249)));
    MENUINFO mi{ sizeof(mi) };
    mi.fMask = MIM_BACKGROUND;
    mi.hbrBack = g_menuLook.bg;
    SetMenuInfo(m, &mi);
    for (int i = 0, n = GetMenuItemCount(m); i < n; ++i) {
        MENUITEMINFOW ii{ sizeof(ii) };
        ii.fMask = MIIM_FTYPE;
        GetMenuItemInfoW(m, i, TRUE, &ii);
        ii.fMask = MIIM_FTYPE | MIIM_DATA;
        ii.dwItemData = (ii.fType & MFT_SEPARATOR) ? kMenuSeparator : kMenuItem;
        ii.fType |= MFT_OWNERDRAW;
        SetMenuItemInfoW(m, i, TRUE, &ii);
    }
}

void EndTrayMenuLook() {
    if (g_menuLook.font) DeleteObject(g_menuLook.font);
    if (g_menuLook.icons) DeleteObject(g_menuLook.icons);
    if (g_menuLook.bg) DeleteObject(g_menuLook.bg);
    g_menuLook = {};
}

// Row layout, in DIPs: 12 margin, 16 check column, 12 gap, the text, 40 to the right edge; rows are 36 high.
void MeasureTrayMenuItem(MEASUREITEMSTRUCT* mis) {
    if (mis->itemData == kMenuSeparator) { mis->itemWidth = 0; mis->itemHeight = MenuPx(9); return; }
    wchar_t text[200] = L"";
    GetMenuStringW(g_menuLook.menu, mis->itemID, text, ARRAYSIZE(text), MF_BYCOMMAND);
    HDC dc = GetDC(nullptr);
    HGDIOBJ old = SelectObject(dc, g_menuLook.font);
    SIZE sz{};
    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &sz);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    // The system adds a check mark's width to every owner-drawn item: take it back off.
    const int added = GetSystemMetricsForDpi(SM_CXMENUCHECK, g_menuLook.dpi) - 1;
    mis->itemWidth = (UINT)std::max(0, MenuPx(12 + 16 + 12) + (int)sz.cx + MenuPx(40) - added);
    mis->itemHeight = MenuPx(36);
}

void DrawTrayMenuItem(const DRAWITEMSTRUCT* dis) {
    HDC dc = dis->hDC;
    RECT rc = dis->rcItem;
    FillRect(dc, &rc, g_menuLook.bg);
    if (dis->itemData == kMenuSeparator) {
        RECT line{ rc.left, (rc.top + rc.bottom) / 2, rc.right, (rc.top + rc.bottom) / 2 + std::max(1, MenuPx(1)) };
        HBRUSH b = CreateSolidBrush(MenuColor(RGB(64, 64, 64), RGB(224, 224, 224)));
        FillRect(dc, &line, b);
        DeleteObject(b);
        return;
    }
    const bool disabled = (dis->itemState & (ODS_GRAYED | ODS_DISABLED)) != 0;
    if ((dis->itemState & ODS_SELECTED) && !disabled) {
        HBRUSH b = CreateSolidBrush(MenuColor(RGB(61, 61, 61), RGB(234, 234, 234)));
        HGDIOBJ oldB = SelectObject(dc, b), oldP = SelectObject(dc, GetStockObject(NULL_PEN));
        RoundRect(dc, rc.left + MenuPx(4), rc.top + MenuPx(2), rc.right - MenuPx(4) + 1, rc.bottom - MenuPx(2) + 1,
                  MenuPx(8), MenuPx(8));
        SelectObject(dc, oldB); SelectObject(dc, oldP);
        DeleteObject(b);
    }
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, disabled ? MenuColor(RGB(120, 120, 120), RGB(160, 160, 160)) : MenuColor(RGB(255, 255, 255), RGB(26, 26, 26)));
    if (dis->itemState & ODS_CHECKED) {
        HGDIOBJ old = SelectObject(dc, g_menuLook.icons);
        RECT c{ rc.left + MenuPx(12), rc.top, rc.left + MenuPx(12 + 16), rc.bottom };
        DrawTextW(dc, L"\uE73E", 1, &c, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(dc, old);
    }
    wchar_t text[200] = L"";
    GetMenuStringW(g_menuLook.menu, dis->itemID, text, ARRAYSIZE(text), MF_BYCOMMAND);
    HGDIOBJ old = SelectObject(dc, g_menuLook.font);
    RECT t{ rc.left + MenuPx(12 + 16 + 12), rc.top, rc.right - MenuPx(12), rc.bottom };
    DrawTextW(dc, text, -1, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, old);
}

// One item per profile, once there are several.
void AppendProfileItems(HMENU m) {
    g_trayProfiles.clear();
    IniDoc doc;
    doc.Load(IniPath());
    if (doc.Unread()) return;
    const std::wstring inUse = ProfileInUse(doc, IniPath());
    auto names = ListProfiles(IniPath(), inUse);
    if (names.size() < 2) return;
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < names.size(); ++i)
        AppendMenuW(m, MF_STRING | (names[i] == inUse ? MF_CHECKED : 0), ID_PROFILE + (UINT)i, (L"Profile: " + names[i]).c_str());
    g_trayProfiles = std::move(names);
}

void ShowTrayMenu() {
    // Kept short: the settings file, its folder and Start with Windows live in the settings window,
    // and saved .ini edits apply by themselves (the folder is watched).
    HMENU m = CreatePopupMenu();
    if (const UpdateStatus u = UpdateCurrent(); u.newer) {
        const std::wstring tag = u.latest.tag[0] == L'v' || u.latest.tag[0] == L'V' ? L"v" + u.latest.tag.substr(1) : L"v" + u.latest.tag;
        AppendMenuW(m, MF_STRING, ID_UPDATE, (L"Update available: " + tag).c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    if (const std::wstring forced = ForcedMenuText(); !forced.empty()) {
        AppendMenuW(m, MF_STRING | MF_CHECKED, ID_FORCED, forced.c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(m, MF_STRING | (g_s.hideClocks ? MF_CHECKED : 0), ID_HIDE, L"Hide clocks");
    AppendMonitorItems(m);
    AppendProfileItems(m);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_SETTINGS, L"Settings…");
    if (!g_s.weatherCity.empty()) AppendMenuW(m, MF_STRING, ID_WEATHER_NOW, L"Refresh weather");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_EXIT, L"Exit");
    POINT pt; GetCursorPos(&pt);
    BeginTrayMenuLook(m, pt);
    SetForegroundWindow(g_ctl);
    TrackPopupMenuEx(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, g_ctl, nullptr);
    PostMessageW(g_ctl, WM_NULL, 0, 0);
    DestroyMenu(m);
    EndTrayMenuLook();
}

// ------------------------------------------------------------------ clock windows

void ScheduleMinute() {
    if (Paused()) return;
    SYSTEMTIME t; GetLocalTime(&t);
    UINT ms = (59 - t.wSecond) * 1000 + (1000 - t.wMilliseconds) + 40;   // just past the next minute
    SetCoalescableTimer(g_ctl, TIMER_MINUTE, ms, nullptr, TIMERV_NO_COALESCING);
}

const double kContrastHysteresis = 4.0;   // L*: switch light <-> dark only this far past BrightThreshold
std::vector<std::unique_ptr<Clock>> g_clocks;   // in z-order: the first sits directly below the icons

Clock* ClockFor(HWND hwnd) {
    if (!hwnd) return nullptr;
    for (auto& c : g_clocks) if (c->hwnd == hwnd) return c.get();
    return nullptr;
}

// The monitors that should show a clock, each with its settings.
// How the tray's HiddenMonitors list names a monitor: its friendly name (stable across
// reconnects, unlike \\.\DISPLAYn), or the device name when the name is missing or shared.
std::wstring MonitorId(const MonitorInfo& m, const std::vector<MonitorInfo>& mons) {
    if (m.name.empty()) return m.device;
    for (auto& o : mons)
        if (o.handle != m.handle && _wcsicmp(o.name.c_str(), m.name.c_str()) == 0) return m.device;
    return m.name;
}

std::vector<std::wstring> SplitList(const std::wstring& v) {   // "a;b" -> {a, b}
    std::vector<std::wstring> out;
    size_t from = 0;
    while (from <= v.size()) {
        const size_t semi = v.find(L';', from);
        std::wstring item = v.substr(from, semi == std::wstring::npos ? std::wstring::npos : semi - from);
        while (!item.empty() && iswspace(item.back())) item.pop_back();
        while (!item.empty() && iswspace(item.front())) item.erase(item.begin());
        if (!item.empty()) out.push_back(item);
        if (semi == std::wstring::npos) break;
        from = semi + 1;
    }
    return out;
}

bool TrayHidden(const std::wstring& id) {
    for (auto& h : SplitList(g_s.hiddenMonitors)) if (_wcsicmp(h.c_str(), id.c_str()) == 0) return true;
    return false;
}

std::vector<Wanted> ComputeWantedClocks(bool includeHidden);
// While a WantedBatch is alive (ApplySettings, Refresh), WantedClocks is worked out once and
// reused: within one of those nothing changes the ini or the monitors, and each answer costs a
// monitor enumeration (driver calls) and an ini read. One settings change used to do ~8 of each.
int g_wantedBatch = 0;
std::vector<Wanted> g_wantedMemo[2];
bool g_wantedHave[2] = {};
struct WantedBatch {
    WantedBatch() { ++g_wantedBatch; }
    ~WantedBatch() {
        if (--g_wantedBatch == 0)
            for (int i = 0; i < 2; ++i) { g_wantedHave[i] = false; g_wantedMemo[i].clear(); }
    }
    WantedBatch(const WantedBatch&) = delete;
    WantedBatch& operator=(const WantedBatch&) = delete;
};

// includeHidden: also the monitors whose clock is switched off (for the tray menu).
std::vector<Wanted> WantedClocks(bool includeHidden) {
    if (g_wantedBatch == 0) return ComputeWantedClocks(includeHidden);
    const int i = includeHidden ? 1 : 0;
    if (!g_wantedHave[i]) { g_wantedMemo[i] = ComputeWantedClocks(includeHidden); g_wantedHave[i] = true; }
    return g_wantedMemo[i];
}

std::vector<Wanted> ComputeWantedClocks(bool includeHidden) {
    const auto mons = EnumMonitors();
    static IniDoc ini;   // kept: while the file can't be read, the sections stay as they last were, like g_s
    if (IniDoc now; now.Load(IniPath()) || !now.Unread()) ini = std::move(now);   // once, not once per [Monitor ...] section per monitor
    const auto sections = MonitorSections(ini);
    std::vector<Wanted> out;
    for (auto& m : PickMonitors(g_s.monitor, mons)) {
        Wanted w{ m, g_s, MonitorId(m, mons) };
        w.trayHidden = TrayHidden(w.id);
        for (auto& spec : sections) {   // later sections win
            const int i = FindMonitor(mons, spec);
            if (i >= 0 && mons[i].handle == m.handle) w.s = MonitorSettingsFrom(ini, w.s, spec);
        }
        if (!includeHidden && (g_s.hideClocks || !w.s.show || w.trayHidden)) continue;
        out.push_back(std::move(w));
    }
    return out;
}

// The settings window's Monitors page and scopes: the Monitor= set, hidden ones too.
std::vector<SettingsMonitor> SettingsMonitors() {
    std::vector<SettingsMonitor> out;
    for (auto& w : WantedClocks(true)) out.push_back({ w.mon, w.id, w.trayHidden, !w.s.show });
    return out;
}

bool AnyClockWants(bool Settings::* key) {
    for (const Wanted& w : WantedClocks()) if (w.s.*key) return true;
    return false;
}

double MaxClockSetting(double Settings::* key) {   // over the clocks on screen ([Clock] if none)
    if (g_clocks.empty()) return g_s.*key;
    double v = g_clocks.front()->s.*key;
    for (auto& c : g_clocks) v = std::max(v, c->s.*key);
    return v;
}

bool Attached() {
    if (g_clocks.empty()) return false;
    DesktopHost h;
    if (!FindDesktopHost(h)) return false;
    for (auto& c : g_clocks)
        if (!c->hwnd || !IsWindow(c->hwnd) || GetAncestor(c->hwnd, GA_PARENT) != h.parent) return false;
    return true;
}

void TrimMemory() { SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1); }

// The sibling clock i sits directly below: the icon layer for the first, then the previous clock.
HWND SlotAbove(size_t i) { return i == 0 ? g_insertAfter : g_clocks[i - 1]->hwnd; }

void RefreshSlot() {
    DesktopHost h;
    g_insertAfter = (FindDesktopHost(h) && h.parent == g_clockParent) ? h.insertAfter : HWND_TOP;
}

// A clock window covers its whole monitor: it has no redirection bitmap, so the size costs
// nothing, and it never has to move while a transition runs (frames are visuals inside it).
// Also re-asserts its slot below the icon layer.
POINT g_placedOrigin{ LONG_MIN, LONG_MIN };   // the virtual screen's top-left when the clocks were last placed

void PlaceWindow(size_t i) {
    Clock& c = *g_clocks[i];
    c.winRc = c.mon.rc;
    POINT p{ c.winRc.left, c.winRc.top };
    MapWindowPoints(HWND_DESKTOP, g_clockParent, &p, 1);
    SetWindowPos(c.hwnd, SlotAbove(i), p.x, p.y, c.winRc.right - c.winRc.left, c.winRc.bottom - c.winRc.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    g_placedOrigin = { GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN) };
}

// On a display change. The desktop window spans the virtual screen, so it moves when the top-left
// monitor comes or goes, and the clocks, its children, move with it: until the refresh re-places them,
// a clock would show over another monitor, at its own monitor's size and colour. So every clock that
// is about to move, or whose monitor is gone or changed, is hidden at once; the refresh shows it again.
void HideDisplacedClocks() {
    const bool moved = GetSystemMetrics(SM_XVIRTUALSCREEN) != g_placedOrigin.x ||
                       GetSystemMetrics(SM_YVIRTUALSCREEN) != g_placedOrigin.y;
    for (auto& c : g_clocks) {
        if (!c->hwnd || !IsWindowVisible(c->hwnd)) continue;
        MONITORINFO mi{ sizeof(mi) };
        const HMONITOR hm = MonitorFromRect(&c->mon.rc, MONITOR_DEFAULTTONULL);
        const bool gone = !hm || !GetMonitorInfoW(hm, &mi) || !EqualRect(&mi.rcMonitor, &c->mon.rc);
        if (!moved && !gone) continue;
        StopAnimation(*c);
        ShowWindow(c->hwnd, SW_HIDE);
        Log(L"display change: hid the clock on %s until it is placed again (%s)", c->mon.device.c_str(),
            gone ? L"its monitor changed" : L"the desktop moved");
    }
}

POINT InWindow(const Clock& c, const RECT& rc) { return { rc.left - c.winRc.left, rc.top - c.winRc.top }; }

bool ShowSingle(const Clock& c) { return g_r.ShowFrame(c.hwnd, c.cur.bmp.Get(), InWindow(c, c.cur.rc)); }

void StopAnimation(Clock& c) {
    if (!c.animating) return;
    if (c.hwnd) KillTimer(c.hwnd, kAnimTimer);
    c.animating = false;
}

// The clocks' monitors, for the wallpaper worker.
// The monitors whose wallpaper matters: those with a clock, and the one in the settings window's preview.
std::vector<RECT> WallpaperRects() {
    std::vector<RECT> r;
    for (auto& c : g_clocks) r.push_back(c->mon.rc);
    if (!IsRectEmpty(&g_previewRc)) r.push_back(g_previewRc);   // (RefreshWallpaper drops duplicates)
    return r;
}

bool AnyAnimating() {
    for (auto& c : g_clocks) if (c->animating) return true;
    return false;
}

// DWM has finished the transition: swap in the exact final frame (one atomic commit).
void FinishAnimation(Clock& c) {
    StopAnimation(c);
    if (c.hwnd && c.cur.hwnd == c.hwnd) ShowSingle(c);
    if (!AnyAnimating()) TrimMemory();
}

// Transition from `from` (on screen now) to c.cur, run by the compositor. Layers (each a
// pre-rendered bitmap with its shadow):
//   - runs of unchanged time characters (e.g. "03:4" in 03:42 -> 03:43) slide from their old
//     to their new centred position at full opacity;
//   - the changed characters of the old and new time crossfade, or (TransitionStyle=roll, the default) each rolls
//     up out of its place as the new one comes in from below;
//   - the date and what is playing stay put, or change in the same way, as a whole; of the weather line only the part
//     that changed does, and what is beside it slides. A line that comes or goes, or changes its colour, crossfades.
Capture* g_capture;

// TransitionStyle: what changes rolls, unless it says fade or Windows' Animation effects are off.
bool ChangesRoll(const Settings& s) {
    if (_wcsicmp(s.transitionStyle.c_str(), L"fade") == 0) return false;
    if (g_capture) return true;   // --demo: the same pictures on every PC
    BOOL on = TRUE;
    return !SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0) || on;
}

bool StartTransition(Clock& c, const Shown& from) {
    using AL = ClockRenderer::AnimLayer;
    const Shown& to = c.cur;
    const POINT o = InWindow(c, from.rc), n = InWindow(c, to.rc);

    // Characters at the same index that didn't change glide; the rest crossfade or roll.
    // (Different lengths, e.g. 9:59 -> 10:00 in 12-hour mode: all of them. A colour change or another corner: all crossfade.)
    const std::wstring& t0 = from.lay.timeText;
    const std::wstring& t1 = to.lay.timeText;
    UINT32 stable = 0;
    const bool sameLook = from.color == to.color && from.dark == to.dark && from.lay.opacity == to.lay.opacity && from.lay.place == to.lay.place;
    if (t0.size() == t1.size() && t0.size() <= 32 && sameLook)
        for (UINT32 i = 0; i < t0.size(); ++i)
            if (t0[i] == t1[i]) stable |= 1u << i;
    const bool dateSame = from.dateKey == to.dateKey;
    const bool weatherSame = from.weatherKey == to.weatherKey;
    const bool mediaSame = from.mediaKey == to.mediaKey;

    std::vector<ComPtr<ID2D1Bitmap1>> keep;   // alive until Animate has copied them
    std::vector<AL> layers;
    auto add = [&](AL::Kind k, ComPtr<ID2D1Bitmap1> b, POINT p0, POINT p1) {
        if (!b) return false;
        keep.push_back(b);
        layers.push_back({ k, b.Get(), (float)p0.x, (float)p0.y, (float)p1.x, (float)p1.y });
        return true;
    };

    // was, now: what leaves and what comes, inside their frames; wasPart, nowPart: the same with room for the shadow, as
    // the bitmaps have it. dx: how far its place moves.
    auto addRoll = [&](ComPtr<ID2D1Bitmap1> out, ComPtr<ID2D1Bitmap1> in, const RECT& was, const RECT& now, const RECT& wasPart,
                       const RECT& nowPart, float dx, double begin, double length) {
        keep.push_back(out);
        keep.push_back(in);
        AL L{ AL::Roll, in.Get(), 0, 0, (float)(n.x + nowPart.left), (float)(n.y + nowPart.top) };
        L.x0 = L.x1 - dx;
        L.y0 = L.y1 - (float)((to.rc.top + now.top) - (from.rc.top + was.top));
        L.old = out.Get();
        L.oldX = (float)(o.x + wasPart.left);
        L.oldY = (float)(o.y + wasPart.top);
        L.top = (float)(n.y + now.top);
        L.bottom = (float)(n.y + now.bottom);
        L.begin = begin;
        L.length = length;
        layers.push_back(L);
    };

    // Rolling: each changed character by itself, one shortly after the other; 9:59 -> 10:00 (no zero in front) as one.
    const bool canRoll = sameLook && ChangesRoll(c.s);
    const bool rolls = canRoll && t0 != t1 && t0.size() <= 32 && t1.size() <= 32;
    if (rolls) {
        const bool whole = t0.size() != t1.size();
        std::vector<UINT32> changed;
        if (whole) changed.push_back(0);
        else for (UINT32 i = 0; i < t0.size(); ++i) if (!(stable & (1u << i))) changed.push_back(i);
        for (size_t j = 0; j < changed.size(); ++j) {
            const UINT32 i = changed[j], mask = whole ? ~0u : 1u << i;
            RECT was{}, now{};   // inside their frames
            if (!g_r.TimeBox(from.lay, i, whole ? (UINT32)t0.size() : i + 1, was) ||
                !g_r.TimeBox(to.lay, i, whole ? (UINT32)t1.size() : i + 1, now))
                return false;
            const RECT wasPart = g_r.WithShadow(from.lay, was), nowPart = g_r.WithShadow(to.lay, now);
            auto out = g_r.RenderFrame(from.lay, from.color, from.dark, false, mask, false, false, &wasPart);
            auto in = g_r.RenderFrame(to.lay, to.color, to.dark, false, mask, false, false, &nowPart);
            if (!out || !in) return false;
            // How far the character's place moves, as for the unchanged ones below; a time of another length has another width.
            float dx = whole ? 0.f : (to.rc.left + g_r.TimeCharX(to.lay, i)) - (from.rc.left + g_r.TimeCharX(from.lay, i));
            if (std::fabs(dx - std::round(dx)) < 0.01f) dx = std::round(dx);
            const auto [begin, length] = roll::Turn((int)j, (int)changed.size());
            addRoll(out, in, was, now, wasPart, nowPart, dx, begin, length);
        }
    }

    // The other lines, where their text changed: the date and the track as a whole, of the weather line the part that did.
    using R = ClockRenderer;
    const bool dateRolls = canRoll && from.lay.dateText != to.lay.dateText;
    const bool weatherRolls = canRoll && from.lay.weather && to.lay.weather && from.lay.weatherText != to.lay.weatherText;
    const bool mediaRolls = canRoll && from.lay.media && to.lay.media && from.lay.mediaText != to.lay.mediaText;
    for (const R::Line line : { R::kDateLine, R::kMediaLine }) {
        const bool date = line == R::kDateLine;
        if (!(date ? dateRolls : mediaRolls)) continue;
        RECT was{}, now{};
        if (!g_r.LineBox(from.lay, line, 0, 0, false, was) || !g_r.LineBox(to.lay, line, 0, 0, false, now)) return false;
        const RECT wasPart = g_r.WithShadow(from.lay, was), nowPart = g_r.WithShadow(to.lay, now);
        auto out = g_r.RenderFrame(from.lay, from.color, from.dark, date, 0, false, !date, &wasPart);
        auto in = g_r.RenderFrame(to.lay, to.color, to.dark, date, 0, false, !date, &nowPart);
        if (!out || !in) return false;
        addRoll(out, in, was, now, wasPart, nowPart, 0, 0, 1);
    }
    if (weatherRolls) {
        const std::wstring &w0 = from.lay.weatherText, &w1 = to.lay.weatherText;
        const roll::Change ch = roll::Changed(w0, w1);
        const UINT32 a = (UINT32)ch.from;
        UINT32 b0 = (UINT32)ch.oldTo, b1 = (UINT32)ch.newTo;
        // How far a place in the line moves: whole px, or the sub-pixel difference is at the start of the motion.
        auto slide = [&](UINT32 i0, UINT32 i1) {
            const float dx = (to.rc.left + g_r.WeatherCharX(to.lay, i1)) - (from.rc.left + g_r.WeatherCharX(from.lay, i0));
            return std::fabs(dx - std::round(dx)) < 0.01f ? std::round(dx) : dx;
        };
        // What stands after it slides beside it, but never into it: where the new part is wider or narrower, the rest of
        // its word rolls too, and where the gap between two words wouldn't be enough, the rest of the line.
        if (b1 < w1.size()) {
            const float off = std::fabs(slide(b0, b1) - slide(a, a)) * 96.f / to.lay.dpi;
            const UINT32 left = (UINT32)w1.size() - b1;
            const UINT32 more = off > to.lay.weatherCap * 0.3f ? left : off > 1.f ? std::min(left, (UINT32)(std::min(w1.find(L' ', b1), w1.size()) - b1)) : 0;
            b0 += more;
            b1 += more;
        }
        auto plain = [](const std::wstring& t, UINT32 i, UINT32 end) {   // nothing in it is higher or lower than a digit
            for (; i < end; ++i) if (!(t[i] >= L'0' && t[i] <= L'9') && t[i] != L'\u2212' && t[i] != L'\u00B0' && t[i] != L' ') return false;
            return true;
        };
        const bool digits = plain(w0, a, b0) && plain(w1, a, b1);
        RECT was{}, now{};
        if (!g_r.LineBox(from.lay, R::kWeatherLine, a, b0, digits, was) || !g_r.LineBox(to.lay, R::kWeatherLine, a, b1, digits, now)) return false;
        const RECT wasPart = g_r.WithShadow(from.lay, was), nowPart = g_r.WithShadow(to.lay, now);
        auto out = g_r.RenderFrame(from.lay, from.color, from.dark, false, 0, true, false, &wasPart, a, b0);
        auto in = g_r.RenderFrame(to.lay, to.color, to.dark, false, 0, true, false, &nowPart, a, b1);
        if (!out || !in) return false;
        addRoll(out, in, was, now, wasPart, nowPart, slide(a, a), 0, 1);
        // What stands before and after it.
        const float dy = (float)((to.rc.top + now.top) - (from.rc.top + was.top));
        const struct { UINT32 i0, i1, end; } rest[] = { { 0, 0, a }, { b0, b1, (UINT32)w1.size() } };
        for (const auto& r : rest) {
            if (r.i1 >= r.end) continue;
            RECT box{};
            if (!g_r.LineBox(to.lay, R::kWeatherLine, r.i1, r.end, false, box)) return false;
            box = g_r.WithShadow(to.lay, box);
            auto bmp = g_r.RenderFrame(to.lay, to.color, to.dark, false, 0, true, false, &box, r.i1, r.end);
            if (!bmp) return false;
            keep.push_back(bmp);
            const float x = (float)(n.x + box.left), y = (float)(n.y + box.top);
            layers.push_back({ AL::Solid, bmp.Get(), x - slide(r.i0, r.i1), y - dy, x, y });
        }
    }

    const bool dateFades = !dateSame && !dateRolls, weatherFades = !weatherSame && !weatherRolls, mediaFades = !mediaSame && !mediaRolls;
    if (!stable && !dateSame && !rolls && !dateRolls && !weatherRolls && !mediaRolls) {
        if (!add(AL::FadeOut, from.bmp, o, o) || !add(AL::FadeIn, to.bmp, n, n)) return false;
    } else {
        const bool timeFades = !rolls && (t0 != t1 || !sameLook || t0.size() > 32);
        const UINT32 changing = timeFades ? ~stable : 0;
        if ((timeFades || dateFades || weatherFades || mediaFades) &&
            (!add(AL::FadeOut, g_r.RenderFrame(from.lay, from.color, from.dark, dateFades, changing, weatherFades, mediaFades), o, o) ||
             !add(AL::FadeIn, g_r.RenderFrame(to.lay, to.color, to.dark, dateFades, changing, weatherFades, mediaFades), n, n)))
            return false;
        // Whatever didn't change among the date and weather lines keeps its pixels and slides
        // from where it was to where it goes (usually nowhere; one pixel when the clock shifts).
        const float k = to.lay.dpi / 96.f;
        auto moved = [&](D2D1_POINT_2F a, D2D1_POINT_2F b) -> POINT {   // screen px the unchanged line moves by
            return { lroundf((to.rc.left + b.x * k) - (from.rc.left + a.x * k)), lroundf((to.rc.top + b.y * k) - (from.rc.top + a.y * k)) };
        };
        // Lines that move by the same amount share one layer.
        struct Still { bool date = false, weather = false, media = false; POINT d{}; };
        std::vector<Still> stills;
        auto keepStill = [&](int which, POINT d) {
            auto it = std::find_if(stills.begin(), stills.end(), [&](const Still& x) { return x.d.x == d.x && x.d.y == d.y; });
            if (it == stills.end()) { stills.push_back({}); it = stills.end() - 1; it->d = d; }
            (which == 0 ? it->date : which == 1 ? it->weather : it->media) = true;
        };
        if (dateSame) keepStill(0, moved(from.lay.dateOrigin, to.lay.dateOrigin));
        if (weatherSame && to.lay.weather && from.lay.weather) keepStill(1, moved(from.lay.weatherOrigin, to.lay.weatherOrigin));
        if (mediaSame && to.lay.media && from.lay.media) keepStill(2, moved(from.lay.mediaOrigin, to.lay.mediaOrigin));
        for (const Still& st : stills)
            if (!add(AL::Solid, g_r.RenderFrame(to.lay, to.color, to.dark, st.date, 0, st.weather, st.media),
                     { n.x - st.d.x, n.y - st.d.y }, n))
                return false;
        for (UINT32 i = 0; i < t0.size();) {
            if (!(stable & (1u << i))) { ++i; continue; }
            UINT32 run = 0, start = i;
            while (i < t0.size() && (stable & (1u << i))) run |= 1u << i++;
            // The run is drawn as the new frame has it and slides into that exact place, so the
            // swap to the static frame at the end is pixel-identical. Lines start on whole pixels,
            // so for a leading run (the usual case) dx is a whole number too and the start matches
            // the old frame exactly; otherwise the sub-pixel difference is at the start of the motion.
            const float dx = (to.rc.left + g_r.TimeCharX(to.lay, start)) - (from.rc.left + g_r.TimeCharX(from.lay, start));
            auto bmp = g_r.RenderFrame(to.lay, to.color, to.dark, false, run, false, false);
            if (!bmp) return false;
            keep.push_back(bmp);
            const float sx = std::fabs(dx - std::round(dx)) < 0.01f ? (float)n.x - std::round(dx) : (float)n.x - dx;
            layers.push_back({ AL::Solid, bmp.Get(), sx, (float)o.y, (float)n.x, (float)n.y });
        }
    }
    if (g_capture) {   // --demo: hand the layers over instead of animating them
        g_capture->layers = layers;
        g_capture->keep = keep;
        g_capture->seconds = FadeMs(c.s) / 1000.0;
        g_capture->alpha = to.lay.opacity / 100.0;
        return true;
    }
    return g_r.Animate(c.hwnd, layers.data(), (int)layers.size(), FadeMs(c.s) / 1000.0, to.lay.opacity / 100.0);
}

// animate: transition from the frame on screen if the text or colour changed.
// Burn-in care: a slow loop within +-range px, one step every 10 minutes (steps of at most 1 px).
POINT PixelShift(const Settings& s) {
    if (!s.pixelShift) return { 0, 0 };
    FILETIME ft; GetSystemTimeAsFileTime(&ft);
    const ULONGLONG step = ((ULONGLONG(ft.dwHighDateTime) << 32) | ft.dwLowDateTime) / (10ULL * 60 * 10000000);
    const double t = double(step % (37ULL * 29)), R = s.pixelShiftRange, tau = 6.283185307179586;
    return { (LONG)lround(R * std::sin(tau * t / 37)), (LONG)lround(R * std::sin(tau * t / 29 + 1.0)) };   // periods ~6 h and ~5 h
}

// The text colour for a frame whose date+time block covers `ink` (screen px): auto-contrast
// against the wallpaper behind it (with hysteresis: darkState is the choice so far), then the
// tint toward the wallpaper's colour.
// dim: the screensaver's darkening of the wallpaper (0..1), which the colour is chosen against.
void ChooseColour(const Settings& s, const MonitorInfo& mon, const RECT& ink, int& darkState, COLORREF& color, bool& dark,
                  double dim, const WallpaperInfo* scene) {
    color = s.color;
    dark = false;
    if (!s.autoContrast && s.tint <= 0) return;
    WallpaperSample ws;
    if (scene ? !SampleWallpaperScene(*scene, ink, ws, dim) : !SampleWallpaper(mon.rc, ink, ws, dim)) return;
    if (s.autoContrast) {
        // Hysteresis: a wallpaper right at the threshold doesn't flip the colour back and forth.
        const double thr = darkState < 0 ? s.brightThreshold
                         : darkState ? s.brightThreshold - kContrastHysteresis
                                     : s.brightThreshold + kContrastHysteresis;
        dark = ws.lightness > thr;
        darkState = dark ? 1 : 0;
        if (dark) color = s.darkColor;
    }
    const COLORREF base = color;
    color = TintColor(base, ws, s.tint / 100.0);
    Log(L"wallpaper %s L*=%.1f rgb(lin)=%.3f,%.3f,%.3f -> %s text #%02X%02X%02X tinted #%02X%02X%02X",
        mon.device.c_str(), ws.lightness, ws.r, ws.g, ws.b, dark ? L"dark" : L"light",
        GetRValue(base), GetGValue(base), GetBValue(base), GetRValue(color), GetGValue(color), GetBValue(color));
}

// AdaptiveLegibility. On a busy wallpaper the average behind the clock can look fine while its
// brightest patches (under light text) or darkest ones (under dark text) come close to the text's
// own lightness, and parts of the lines vanish into them. How close they come sets the boost,
// 0..1: from a gap of kLegibleGapNone L* (no help needed) down to kLegibleGapFull (all of it).
constexpr double kLegibleGapNone = 35, kLegibleGapFull = 15;   // a smooth mid-tone sky (gap ~33) reads fine as it is

// How far (L*) the clashing tenth of the wallpaper stays from the text.
double LegibilityGap(const WallpaperSample& ws, COLORREF text, bool darkText) {
    auto lin = [](int v) { return SrgbToLinear(v / 255.0); };
    const double textL = LStar(0.2126 * lin(GetRValue(text)) + 0.7152 * lin(GetGValue(text)) + 0.0722 * lin(GetBValue(text)));
    return darkText ? ws.lightLo - textL : textL - ws.lightHi;
}

double LegibilityNeed(const WallpaperSample& ws, COLORREF text, bool darkText) {
    const double gap = LegibilityGap(ws, text, darkText);
    const double t = std::clamp((kLegibleGapNone - gap) / (kLegibleGapNone - kLegibleGapFull), 0.0, 1.0);
    return std::round(t * t * (3 - 2 * t) * 10) / 10;   // in steps, so a pixel shift doesn't redraw every line
}

// Moves the frame's shadow toward kLegibleShadow* as the wallpaper needs; never weakens it. Someone who turned the
// shadow off gets none. The opacity is left as set too: how the text looks stays the user's choice, and the settings
// window says when it is hard to read (JudgeOpacity).
void ApplyLegibility(const Settings& s, const Legibility& leg, FrameLayout& f) {
    f.legibility = s.adaptiveLegibility && s.shadow ? leg.need : 0;
    if (f.legibility <= 0 || f.shadowLayers) return;   // (the layers take it from f.legibility: ShadowOf)
    const double k = f.legibility;
    auto toward = [k](double from, double to) { return from + (std::max(from, to) - from) * k; };
    f.shadowOpacity = toward(s.shadowOpacity, kLegibleShadowOpacity);
    f.shadowBlur = toward(s.shadowBlur, kLegibleShadowBlur);
}

// The need for the chosen text colour over `ws` (the wallpaper behind all the lines). Auto-contrast
// goes by the average, which on a busy wallpaper can sit right at its threshold; when the text needs
// help, the other colour may clash less (light text with a dark shadow over bright gaps in dark
// foliage, say), and is used instead when it clearly needs less.
// clouds: how opaque the weather effect's clouds in front of that wallpaper are (FxCloudsOver). They count for the need,
// not for the colour, which would otherwise change with the weather.
Legibility LegibleChoice(const Settings& s, const WallpaperSample& ws, COLORREF& color, bool& dark, double clouds) {
    if (s.adaptiveLegibility && s.autoContrast && LegibilityNeed(ws, color, dark) > 0) {
        // Light text counts 10 L* better: its dark shadow covers more than dark text's faint light halo.
        const COLORREF alt = TintColor(dark ? s.color : s.darkColor, ws, s.tint / 100.0);
        auto score = [&](COLORREF c, bool d) { return LegibilityGap(ws, c, d) + (d ? 0 : 10); };
        if (score(alt, !dark) > score(color, dark) + 3) { color = alt; dark = !dark; }
    }
    WallpaperSample seen = ws;
    if (clouds > 0) {   // near white over a dark wallpaper, pale grey over a bright one (FxParamsFor), blended as greys
        const double tone = ws.lightness > 60 ? 70 : 90;
        auto over = [&](double l) { return LStar(SrgbToLinear(GreyOf(l) + (GreyOf(tone) - GreyOf(l)) * clouds)); };
        seen.lightLo = std::min(ws.lightLo, over(ws.lightLo));   // (a gap between two clouds shows the wallpaper as it is)
        seen.lightHi = std::max(ws.lightHi, over(ws.lightHi));
    }
    return { LegibilityNeed(seen, color, dark), GreyOf(dark ? seen.lightLo : seen.lightHi) };
}

// The same for the frame placed with its bitmap's top-left at `pos` (screen px) on `mon`.
Legibility LegibilityOver(const Settings& s, const MonitorInfo& mon, const RECT& rc, COLORREF& color, bool& dark, double dim,
                          const WallpaperInfo* scene) {
    if (!s.adaptiveLegibility) return {};
    WallpaperSample ws;
    if (scene ? !SampleWallpaperScene(*scene, rc, ws, dim) : !SampleWallpaper(mon.rc, rc, ws, dim)) return {};
    const bool wasDark = dark;
    const double clouds = scene ? 0 : FxCloudsOver(s, mon, rc);   // (the screensaver has no effects)
    const Legibility leg = LegibleChoice(s, ws, color, dark, clouds);
    Log(L"legibility %s: L* %.0f..%.0f (mean %.0f), clouds %.2f -> %.1f%s", mon.device.c_str(), ws.lightLo, ws.lightHi,
        ws.lightness, clouds, leg.need,
        dark != wasDark ? (dark ? L", dark text instead" : L", light text instead") : L"");
    return leg;
}

Legibility LegibilityAt(const Settings& s, const MonitorInfo& mon, const FrameLayout& lay, POINT pos, COLORREF& color, bool& dark) {
    RECT rc = lay.g.lines;
    OffsetRect(&rc, pos.x, pos.y);
    return LegibilityOver(s, mon, rc, color, dark);
}

// s.opacity is Opacity itself: by night NightOpacity is meant to be faint.
void JudgeOpacity(const Settings& s, const MonitorInfo& mon, const Shown& f, SettingsPreview& out) {
    RECT rc = f.lay.g.lines;
    OffsetRect(&rc, f.rc.left, f.rc.top);
    WallpaperSample ws;
    if (!SampleWallpaper(mon.rc, rc, ws)) return;
    COLORREF color = f.color;   // (copies: the frame's own choice stands)
    bool dark = f.dark;
    Settings keep = s;
    keep.autoContrast = false;
    const Legibility leg = LegibleChoice(keep, ws, color, dark, FxCloudsOver(s, mon, rc));
    const double text = GreyOf(color), solid = ContrastRatio(text, leg.back);
    // Faint, and because of the opacity: where solid text would hardly read better, the wallpaper is what clashes.
    // At 0 the text is hidden on purpose.
    auto faint = [&](double a) {
        if (a <= 0) return false;
        const double r = ContrastRatio(leg.back + (text - leg.back) * a, leg.back);
        return r < kFaintRatio && solid > r * 1.2;
    };
    const double clear = OpacityFor(text, leg.back, kFaintRatio, dark);
    auto percent = [](double v) { return v > 1 ? 0 : (int)std::ceil(v * 20 - 1e-6) * 5; };
    out.faintClock = faint(s.opacity / 100);
    out.clearClock = percent(clear);
    out.faintLines = (f.lay.weather || f.lay.media) && faint(s.opacity / 100 * s.secondaryOpacity / 100);
    out.clearLines = s.opacity > 0 ? percent(clear / (s.opacity / 100)) : 0;
}

// The debug menu's Simulate weather is set (debug mode only): it wins over WeatherEffectsForce.
bool DebugSimulating() { return g_s.debugMode && g_s.debugWeatherCode >= 0; }

// The debug menu's Fixed time. Everything that is real goes on by the real clock: the timers, fetching the
// weather, how old a reading is, the screensaver.
int DebugFixedTime() { return g_s.debugMode && g_s.debugTimeOn ? ParseHm(g_s.debugTime) : -1; }

ULONGLONG ClockNow(SYSTEMTIME* local) {
    SYSTEMTIME t; GetLocalTime(&t);
    ULONGLONG utc = NowUtc();
    if (const int m = DebugFixedTime(); m >= 0) {
        utc += (LONGLONG)(m - (t.wHour * 60 + t.wMinute)) * 60 * 10000000;
        t.wHour = (WORD)(m / 60);
        t.wMinute = (WORD)(m % 60);
    }
    if (local) *local = t;
    return utc;
}

// The debug menu's Play the number change: the digits show one time, go over to the next as they do when the
// minute changes, and come back to the time the clock shows. Only the digits: the rest stays as it is.
int g_playShown = -1;    // the time they show meanwhile, minutes after midnight; -1 = nothing plays
int g_playNext = -1;     // the time they go over to; -1 = back to the clock's
const UINT kPlayHoldMs = 700;   // each time stands still this long

// The display name of the effect WeatherEffectsForce shows on a clock with these settings (as
// the settings window lists it), or nullptr: not forced, effects off, or the debug menu's
// simulated weather wins.
const wchar_t* ForcedEffectName(const Settings& s) {
    static const struct { const wchar_t *key, *name; } kNames[] = {
        { L"sun", L"Sun" }, { L"moon", L"Moon" }, { L"clouds-light", L"Light clouds" }, { L"clouds", L"Clouds" }, { L"clouds-heavy", L"Heavy clouds" }, { L"fog", L"Fog" },
        { L"rain-light", L"Light rain" }, { L"rain", L"Rain" }, { L"rain-heavy", L"Heavy rain" }, { L"sleet", L"Freezing rain" },
        { L"thunder", L"Thunderstorm" }, { L"hail", L"Hail" }, { L"snow-light", L"Light snow" }, { L"snow", L"Snow" }, { L"snow-heavy", L"Heavy snow" },
    };
    if (!s.weatherEffects || DebugSimulating()) return nullptr;
    for (auto& n : kNames)
        if (_wcsicmp(s.weatherEffectsForce.c_str(), n.key) == 0) return n.name;
    return nullptr;
}

// The tray menu's item for forced effects, "Always rain (click to stop)", or "" when no clock has one.
std::wstring ForcedMenuText() {
    const wchar_t* one = nullptr;
    for (auto& c : g_clocks)
        if (const wchar_t* n = ForcedEffectName(c->s)) {
            if (one && wcscmp(one, n) != 0) return L"Always the same weather (click to stop)";   // monitors differ
            one = n;
        }
    if (!one) return L"";
    std::wstring name = one;
    name[0] = towlower(name[0]);
    if (name == L"thunderstorm") name += L"s";
    return L"Always " + name + L" (click to stop)";
}

// A forced effect says so under the clock for kForcedNoteMs: when it is picked, and each time Overlook
// starts, so a sky that ignores the weather is never a mystery. After that only the tray menu and the
// settings window say it. By monitor, not by clock: clocks are rebuilt when monitors come and go.
const ULONGLONG kForcedNoteMs = 10 * 1000;
struct ForcedNote { std::wstring device; const wchar_t* name; ULONGLONG until; };
std::vector<ForcedNote> g_forcedNotes;

bool ForcedNoteShows(const Clock& c, const wchar_t* forced) {
    auto it = std::find_if(g_forcedNotes.begin(), g_forcedNotes.end(), [&](auto& n) { return n.device == c.mon.device; });
    if (!forced) {
        if (it != g_forcedNotes.end()) g_forcedNotes.erase(it);
        return false;
    }
    const ULONGLONG now = GetTickCount64();
    if (it == g_forcedNotes.end()) {
        g_forcedNotes.push_back({ c.mon.device, nullptr, 0 });
        it = g_forcedNotes.end() - 1;
    }
    if (it->name != forced) {   // (the names are ForcedEffectName's own literals)
        it->name = forced;
        it->until = now + kForcedNoteMs;
        SetTimer(g_ctl, TIMER_FORCED, (UINT)kForcedNoteMs + 50, nullptr);
    }
    return now < it->until;
}

// Debug mode (settings window, Ctrl+Shift+D) says so under every clock, so screenshots and
// feedback make clear the effects may be simulated; a forced effect is named next to it.
void ShowDebugBadge(const Clock& c) {
    if (!c.hwnd) return;
    const FrameLayout& lay = c.cur.lay;
    const int gap = (int)lround(6 * c.mon.dpi / 96.0);
    const wchar_t* forced = ForcedEffectName(c.s);
    const bool note = ForcedNoteShows(c, forced);
    std::wstring text = g_s.debugMode ? L"DEBUG MODE" : L"";
    if (DebugFixedTime() >= 0) text += L"  ·  FAKE TIME";
    if (g_s.debugMode && g_s.debugWeatherLine && c.s.showWeather) text += L"  ·  FAKE WEATHER";
    if (forced && (g_s.debugMode || note)) {
        std::wstring name = forced;
        for (auto& ch : name) ch = towupper(ch);
        text += g_s.debugMode ? L"  ·  " + name + L" FORCED" : name + L", ALWAYS ON";
    }
    // Centred under the clock, or in a corner at the margin the clock's lines end at.
    g_r.ShowBadge(c.hwnd, text, g_s.debugMode, c.cur.rc.left + lay.g.anchorX - c.winRc.left,
                  c.cur.rc.top + lay.g.lines.bottom + gap - c.winRc.top, !lay.place.corner ? 0.5f : lay.place.right ? 1.f : 0.f,
                  (float)c.mon.dpi);
}

// The desktop clock's frame for settings `s0` on `mon`, laid out, placed and coloured, not yet drawn: f.lay,
// f.rc, f.win, the colour and the keys. No window is touched (Render and the settings window's preview share
// it). darkState: the auto-contrast choice so far (the hysteresis), updated.
bool BuildDesktopFrame(const Settings& s0, const MonitorInfo& mon, HWND hwnd, int& darkState, Shown& f, FrameText& tx) {
    Settings s = s0;   // copy: the night opacity applies to this frame only
    SYSTEMTIME t;
    const ULONGLONG now = ClockNow(&t);

    tx.night = s.nightDim && IsNight(t, now, s);
    if (tx.night) s.opacity = s.nightOpacity;
    tx.date = FormatDate(t, s);
    if (g_playShown >= 0) { t.wHour = (WORD)(g_playShown / 60); t.wMinute = (WORD)(g_playShown % 60); }
    tx.time = FormatTime(t, s);
    WeatherReading wr;
    bool haveWeather = !g_s.weatherCity.empty() && WeatherLatest(g_s.weatherCity, wr);
    if (g_s.debugMode && g_s.debugWeatherLine) {
        const double latitude = wr.latitude;
        wr = MadeUpReading(now, s, g_s.weatherFahrenheit, g_s.debugWeatherCode >= 0 ? g_s.debugWeatherCode : 63, !haveWeather || DayAt(wr, now));
        wr.latitude = latitude;   // (the moon's lit side)
        haveWeather = true;
    } else if (haveWeather && DebugFixedTime() >= 0) {   // as old as it really is, not as the fixed time makes it
        const ULONGLONG at = ((ULONGLONG(wr.fetchedUtc.dwHighDateTime) << 32) | wr.fetchedUtc.dwLowDateTime) + (now - NowUtc());
        wr.fetchedUtc = { (DWORD)at, (DWORD)(at >> 32) };
    }
    if (g_s.debugMode) wr.moon = g_s.debugMoonPhase;
    tx.media = MediaText(s, &tx.mediaPaused);
    if (!PrepareFitted(g_r, s, mon.dpi, tx.date, tx.time, haveWeather ? &wr : nullptr, now, g_s.weatherFahrenheit,
                       f.lay, &tx.weather, nullptr, tx.media, RoomFor(mon, s, s.horizontalOffset))) {
        Log(L"layout failed");
        return false;
    }
    if (tx.mediaPaused) f.lay.mediaAlpha = (float)(s.nowPlayingPausedOpacity / 100.0);
    const ClockGeometry& g = f.lay.g;

    const POINT shift = PixelShift(s);
    POINT pos = DesktopPos(mon.rc, mon.work, mon.dpi, s, g);   // screen px
    pos.x += shift.x; pos.y += shift.y;

    RECT ink = g.ink;
    OffsetRect(&ink, pos.x, pos.y);
    ChooseColour(s, mon, ink, darkState, f.color, f.dark);
    const Legibility leg = LegibilityAt(s, mon, f.lay, pos, f.color, f.dark);   // (may change the colour)
    ApplyLegibility(s, leg, f.lay);
    if (darkState >= 0) darkState = f.dark ? 1 : 0;   // (the hysteresis follows a switch made for legibility)

    f.rc = { pos.x, pos.y, pos.x + g.width, pos.y + g.height };
    f.win = mon.rc;
    f.hwnd = hwnd;
    wchar_t col[64]; swprintf_s(col, L"|%06X|%.0f|%d|%u|%.2f", (unsigned)f.color, s.opacity, f.dark ? 1 : 0, g_styleGen, f.lay.legibility);
    f.dateKey = tx.date + col;
    f.weatherKey = tx.weather + col;
    f.mediaKey = tx.media + col + (tx.mediaPaused ? L"|paused" : L"");
    f.key = f.dateKey + L"|" + tx.time + L"|" + tx.weather + L"|" + f.mediaKey;   // (mediaKey carries the paused state)
    return true;
}

void Render(size_t i, bool animate) {
    Clock& c = *g_clocks[i];
    if (!c.hwnd) return;
    const MonitorInfo& mon = c.mon;
    Shown f;
    FrameText tx;
    if (!BuildDesktopFrame(c.s, mon, c.hwnd, c.darkState, f, tx)) return;
    const ClockGeometry& g = f.lay.g;
    const POINT pos{ f.rc.left, f.rc.top };
    // Same text, colour, style and place as what is on screen, or as a running transition is
    // heading to (e.g. a settings broadcast on unlock, or a second wallpaper notification during
    // the colour fade): nothing to draw, just keep the slot. Redrawing would cut the fade short.
    if (c.cur.bmp && c.cur.hwnd == c.hwnd && c.cur.key == f.key && EqualRect(&c.cur.rc, &f.rc) &&
        EqualRect(&c.cur.win, &f.win) && c.cur.lay.dpi == f.lay.dpi) {
        PlaceWindow(i);
        ShowDebugBadge(c);
        Log(L"render %s: unchanged", mon.device.c_str());
        return;
    }
    f.bmp = g_r.RenderFrame(f.lay, f.color, f.dark);
    if (!f.bmp) { Log(L"render failed"); return; }

    const bool wantAnim = animate && c.s.transitionMs > 0 && c.cur.bmp && c.cur.hwnd == c.hwnd &&
                          c.cur.lay.dpi == f.lay.dpi && EqualRect(&c.cur.win, &f.win) && c.cur.key != f.key;
    StopAnimation(c);   // a running transition just jumps ahead to the new frame
    PlaceWindow(i);
    Shown from = std::move(c.cur);
    c.cur = std::move(f);
    const bool anim = wantAnim && StartTransition(c, from);
    if (anim) {
        c.animating = true;
        // DWM runs the animation; we only come back to swap in the final static frame.
        SetTimer(c.hwnd, kAnimTimer, (UINT)FadeMs(c.s) + 60, nullptr);
    } else {
        ShowSingle(c);
    }
    ShowDebugBadge(c);
    Log(L"render %s %s on %s (%d dpi) at %d,%d %dx%d%s%s [%s] [%s]", tx.date.c_str(), tx.time.c_str(), mon.device.c_str(),
        mon.dpi, pos.x, pos.y, g.width, g.height, tx.night ? L" night" : L"", anim ? L" (transition)" : L"",
        Private(tx.weather).c_str(), Private(tx.media).c_str());
}

void RenderAll(bool animate = false) {
    if (g_clocks.empty() || Paused()) return;   // drawn when the displays come back
    RefreshSlot();
    // A monitor the wallpaper worker hasn't looked at yet (at start, after a display change): wait for
    // it a little, so the first frame has its colour. Bounded, and once per monitor: an Explorer that is hung
    // or can't tell doesn't stall the desktop at every redraw.
    std::vector<RECT> unknown;
    for (auto& c : g_clocks) if (!WallpaperKnown(c->mon.rc)) unknown.push_back(c->mon.rc);
    if (!unknown.empty() && !WaitForWallpaper(unknown, kWallpaperWaitMs))
        Log(L"wallpaper: no answer from Explorer yet; drawing without it for now");
    for (size_t i = 0; i < g_clocks.size(); ++i) Render(i, animate);
    UpdateEffects();
    if (!AnyAnimating()) TrimMemory();   // idle until the next minute: hand the pages back
    SettingsWindowPreviewDirty();   // (the settings window's preview shows these frames)
}

// The debug page's buttons. allDigits: 09:59 -> 10:00, else a change of the last digit alone, to the time shown now
// (or from it, when its last digit is a 0: the minute before has another ten).
void PlayDigits(bool allDigits) {
    if (g_clocks.empty() || Paused()) return;
    SYSTEMTIME t;
    ClockNow(&t);
    const int now = t.wHour * 60 + t.wMinute;
    g_playShown = allDigits ? 9 * 60 + 59 : now % 10 ? now - 1 : now;
    g_playNext = g_playShown + 1;
    RenderAll();
    SetTimer(g_ctl, TIMER_PLAY, kPlayHoldMs, nullptr);
}

void PlayDigitsStep() {
    g_playShown = g_playNext;
    g_playNext = -1;
    if (g_playShown < 0) KillTimer(g_ctl, TIMER_PLAY);
    else SetTimer(g_ctl, TIMER_PLAY, (UINT)MaxClockSetting(&Settings::transitionMs) + kPlayHoldMs, nullptr);
    RenderAll(true);
}

void DestroyClocks() {
    auto old = std::move(g_clocks);   // emptied first, so their WM_DESTROY doesn't ask to re-attach
    g_clocks.clear();
    for (auto& c : old) {
        if (!c->hwnd) continue;
        g_r.ReleaseTarget(c->hwnd);
        if (IsWindow(c->hwnd)) DestroyWindow(c->hwnd);
    }
}

bool Attach(const DesktopHost& h, std::vector<Wanted>& want) {
    DestroyClocks();
    g_clockParent = h.parent;
    g_insertAfter = h.insertAfter;
    std::wstring where;
    for (auto& w : want) {
        auto c = std::make_unique<Clock>();
        c->mon = w.mon;
        c->s = std::move(w.s);
        c->hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                                  kClockClass, L"Overlook", WS_CHILD | WS_DISABLED | WS_CLIPSIBLINGS,
                                  0, 0, 1, 1, h.parent, nullptr, g_inst, nullptr);
        if (!c->hwnd) { Log(L"CreateWindow failed %lu", GetLastError()); DestroyClocks(); return false; }
        where += (where.empty() ? L"" : L", ") + c->mon.device;
        g_clocks.push_back(std::move(c));
    }
    Log(L"attached %zu clock(s) (%s) to %p (%s layout), below %p", g_clocks.size(), where.c_str(), h.parent,
        h.modern ? L"24H2+" : L"legacy", h.insertAfter);
    HookDesktop();
    RenderAll();
    return true;
}

// The first lines of a log: what a bug report needs to know about this PC. The exe's folder is
// shown relative to the user's profile, so the account name stays out of the file.
// "major.minor.build.UBR", as winver shows it (RtlGetVersion: GetVersionEx lies to unmanifested apps).
std::wstring WindowsVersion() {
    RTL_OSVERSIONINFOW v{ sizeof(v) };
    using RtlGetVersionFn = LONG(WINAPI*)(RTL_OSVERSIONINFOW*);
    if (auto get = (RtlGetVersionFn)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")) get(&v);
    DWORD ubr = 0, cb = sizeof(ubr);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR", RRF_RT_REG_DWORD,
                 nullptr, &ubr, &cb);
    wchar_t s[64];
    swprintf_s(s, L"%lu.%lu.%lu.%lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber, ubr);
    return s;
}

void LogHeader() {
    if (!g_logEnabled) return;
    std::wstring exe = ExePath();
    wchar_t profile[MAX_PATH] = L"";
    const DWORD pl = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
    if (pl && pl < MAX_PATH && _wcsnicmp(exe.c_str(), profile, pl) == 0) exe = L"%USERPROFILE%" + exe.substr(pl);
    Log(L"---- start Overlook %hs, %s", OVERLOOK_VERSION_STR, exe.c_str());
    if (SettingsMovedToAppData())
        Log(L"settings: the exe's folder can't be written; using %%APPDATA%%\\Overlook (an Overlook.ini beside the exe is ignored)");
    Log(L"windows %s", WindowsVersion().c_str());
    for (const MonitorInfo& m : EnumMonitors()) {
        DEVMODEW dm{}; dm.dmSize = sizeof(dm);
        const DWORD hz = EnumDisplaySettingsW(m.device.c_str(), ENUM_CURRENT_SETTINGS, &dm) ? dm.dmDisplayFrequency : 0;
        Log(L"monitor %s \"%s\": %ldx%ld at %ld,%ld, %u dpi (%u%%), %lu Hz%s", m.device.c_str(), m.name.c_str(),
            m.rc.right - m.rc.left, m.rc.bottom - m.rc.top, m.rc.left, m.rc.top, m.dpi, m.dpi * 100 / 96, hz,
            m.primary ? L", primary" : L"");
    }
}

// Called whenever the desktop, the monitors or the settings may have changed: (re)creates the
// clock windows if needed and hands each clock its monitor and settings.
// Returns true if the windows were (re)created (and drawn).
bool EnsureAttached() {
    auto want = WantedClocks();
    DesktopHost h;
    const bool host = FindDesktopHost(h);
    bool same = host && h.parent == g_clockParent && want.size() == g_clocks.size();
    for (size_t i = 0; same && i < want.size(); ++i) {
        const Clock& c = *g_clocks[i];
        same = c.hwnd && IsWindow(c.hwnd) && GetAncestor(c.hwnd, GA_PARENT) == h.parent &&
               c.mon.device == want[i].mon.device && EqualRect(&c.mon.rc, &want[i].mon.rc);
    }
    if (same) {
        for (size_t i = 0; i < want.size(); ++i) {
            g_clocks[i]->mon = want[i].mon;   // e.g. a new DPI
            g_clocks[i]->s = std::move(want[i].s);
        }
        g_attachFailures = 0;
        return false;
    }
    if (host && Attach(h, want)) {
        g_attachFailures = 0;
        // Explorer sometimes rebuilds the desktop right after starting; double-check shortly after.
        SetTimer(g_ctl, TIMER_HEALTH, 5000, nullptr);
        return true;
    }
    ++g_attachFailures;
    SetTimer(g_ctl, TIMER_ATTACH, g_attachFailures < 30 ? 1000 : 10000, nullptr);
    return false;
}

// One checkbox per monitor of the Monitor= set, when there is more than one or one is hidden
// (so a hidden clock can always be brought back from here).
void AppendMonitorItems(HMENU m) {
    g_trayMonitors.clear();
    const auto all = WantedClocks(true);
    bool anyHidden = false;
    for (auto& w : all) anyHidden |= w.trayHidden || !w.s.show;
    if (all.size() < 2 && !anyHidden) return;
    auto nameOf = [](const MonitorInfo& mon) { return mon.name.empty() ? mon.device : mon.name; };
    for (size_t i = 0; i < all.size(); ++i) {
        const MonitorInfo& mon = all[i].mon;
        const bool inSettings = !all[i].s.show;   // Show=0 in a [Monitor ...] section: edited there, not here
        // The resolution only tells apart monitors that share a name.
        bool shared = false;
        for (size_t j = 0; j < all.size(); ++j)
            shared |= j != i && _wcsicmp(nameOf(all[j].mon).c_str(), nameOf(mon).c_str()) == 0;
        wchar_t size[40] = L"";
        if (shared) swprintf_s(size, L"  (%ld\u00D7%ld)", mon.rc.right - mon.rc.left, mon.rc.bottom - mon.rc.top);
        wchar_t label[200];
        swprintf_s(label, L"%s%s%s", nameOf(mon).c_str(), size, inSettings ? L"  \u2013 Show=0 in settings" : L"");
        g_trayMonitors.push_back({ all[i].id, all[i].trayHidden, inSettings });
        AppendMenuW(m, MF_STRING | (!all[i].trayHidden && !inSettings ? MF_CHECKED : 0) |
                    (g_s.hideClocks || inSettings ? MF_GRAYED : 0), ID_MONITOR + (UINT)i, label);
    }
}

void SetPaused(bool displayOff, bool locked) {
    g_displayOff = displayOff;
    g_locked = locked;
    if (g_pausedNow == Paused()) return;
    g_pausedNow = Paused();
    Log(L"%s (display %s, session %s%s)", Paused() ? L"paused" : L"resumed", displayOff ? L"off" : L"on",
        locked ? L"locked" : L"unlocked", GetSystemMetrics(SM_REMOTESESSION) ? L", remote" : L"");
    if (Paused()) {
        KillTimer(g_ctl, TIMER_MINUTE);
        UpdateEffects();   // nothing animates while nobody can see it: DWM can go idle
        return;
    }
    Refresh();   // catch up at once, no transition: the screen has just come back
    if (g_weatherDue) {
        g_weatherDue = false;
        if (!g_s.weatherCity.empty()) SetTimer(g_ctl, TIMER_WEATHER, kWeatherEveryMs, nullptr);
        FetchWeather();
    }
}

LRESULT CALLBACK ClockProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_NCHITTEST:    return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND:   return 1;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(hwnd, &ps); EndPaint(hwnd, &ps); return 0; }   // content is a DComp visual
    case WM_TIMER:
        if (wp == kAnimTimer) {
            if (Clock* c = ClockFor(hwnd)) FinishAnimation(*c);
            else KillTimer(hwnd, kAnimTimer);
        }
        return 0;
    case WM_DESTROY:
        // Our parent belongs to Explorer; if Explorer exits, we're destroyed with it.
        if (Clock* c = ClockFor(hwnd)) {
            c->hwnd = nullptr;
            c->animating = false;
            g_r.ReleaseTarget(hwnd);
            if (g_ctl) PostMessageW(g_ctl, WM_APP_REATTACH, 0, 0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ------------------------------------------------------------------ settings

// Overlook.ini is there but another program has it locked: try again soon, then less and less often.
void RetrySettings() {
    // Logged once, not at every try: the log is in the folder this program watches, so each line would bring the
    // next try forward to 0.3 s from now, with another line.
    if (!g_iniRetryMs) Log(L"settings: Overlook.ini can't be read now; trying again until it can");
    g_iniRetryMs = std::clamp(g_iniRetryMs * 2, 500u, 60000u);
    SetTimer(g_ctl, TIMER_RELOAD, g_iniRetryMs, nullptr);
}

bool ApplySettings() {   // false: the file can't be read now, and nothing changed
    bool unread = false;
    const Settings old = g_s, now = LoadSettings(&unread);
    if (unread) { RetrySettings(); return false; }   // not the defaults: they would also switch Start with Windows off
    g_iniRetryMs = 0;
    g_s = now;
    WantedBatch batch;   // (after g_s: the clocks follow the new settings)
    ++g_styleGen;   // fonts, sizes, shadow... may have changed: redraw even if the text didn't
    g_logEnabled = g_s.log;
    g_logPrivate = g_s.logPrivate;
    if (g_s.log && !old.log) LogHeader();   // logging just switched on: say what this is running on
    if (g_s.debugMode != old.debugMode) Log(L"debug mode %s", g_s.debugMode ? L"on" : L"off");
    if (const int m = DebugFixedTime(); m >= 0) Log(L"debug: the time is fixed at %02d:%02d", m / 60, m % 60);
    g_iniTime = IniWriteTime();
    if (g_s.startWithWindows != IsAutostartEnabled()) SetAutostart(g_s.startWithWindows);
    if (g_s.trayIcon != old.trayIcon) UpdateTray();   // (its look follows DPI and theme, handled where they change)
    UpdateMediaWatch();
    // (The decoded wallpapers are kept: no setting changes how they are decoded, and decoding them
    // again cost 40-100 ms per monitor on every settings change.)
    for (auto& c : g_clocks) c->darkState = -1;   // BrightThreshold etc. may have changed: decide afresh
    // AirQuality newly on (anywhere): fetch now rather than at the next half hour.
    const bool airNow = !g_airWanted && AnyClockWants(&Settings::airQuality);
    if (g_s.weatherCity != old.weatherCity || g_s.weatherFahrenheit != old.weatherFahrenheit ||
        g_s.rainHours != old.rainHours || airNow) {
        g_weatherFailures = 0;
        if (!g_s.weatherCity.empty()) SetTimer(g_ctl, TIMER_WEATHER, kWeatherEveryMs, nullptr);
        FetchWeather();
    }
    if (g_s.checkForUpdates != old.checkForUpdates || g_s.updateBeta != old.updateBeta) {
        UpdateInit(g_s.checkForUpdates, g_s.updateBeta);
        ScheduleUpdates(10 * 1000);   // switched on, or a new channel: look soon
    }
    SettingsWindowReloaded();
    return true;
}

// animate: fade if what the clock says or its colour changed (e.g. an edited Color/Tint).
void Refresh(bool animate) {
    WantedBatch batch;
    UpdateMediaWatch();   // monitors may have come or gone, with their [Monitor ...] NowPlaying
    UpdateFxWatch();      // ... and their WeatherEffects
    if (!EnsureAttached()) RenderAll(animate);
    ScheduleMinute();
}

bool PreviewForSettings(HMONITOR h, bool saver, UINT pw, UINT ph, SettingsPreview& out);   // (below, with the screensaver code)

LRESULT CALLBACK CtlProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_msgTaskbarCreated && g_msgTaskbarCreated) {   // Explorer (re)started
        Log(L"TaskbarCreated");
        g_trayAdded = false;
        UpdateTray();
        EnsureAttached();
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        switch (wp) {
        case TIMER_MINUTE:
            if (const bool fxLost = weatherfx::TakeDeviceLost(); g_r.DeviceLost() || fxLost) {
                // rebuild the composition from scratch: new devices, frames, effects
                g_r.ResetDevices();
                for (auto& c : g_clocks) { StopAnimation(*c); c->cur = Shown(); c->fxKey.clear(); c->fxHidden = false; }
                Log(L"composition rebuilt");
                Refresh();
                UpdateEffects();
                break;   // (Refresh schedules the minute)
            }
            if (!Attached()) EnsureAttached();
            // A picture rewritten in place, or a change no signal reported: the worker checks the files'
            // stamps, and asks Explorer again every few minutes.
            RefreshWallpaper(WallpaperRects(), false);
            // Another app's screensaver, started on idle, comes with no event: look once a minute.
            if (g_fxWatching && UpdateCoverage()) UpdateEffects();
            {
                // A scale change on a monitor other than the one this hidden window counts as its own
                // sends no WM_DPICHANGED here: notice it at the next minute and lay the clock out again.
                bool dpiMoved = false;
                for (auto& c : g_clocks) {
                    UINT dx = 0, dy = 0;
                    if (c->mon.handle && SUCCEEDED(GetDpiForMonitor(c->mon.handle, MDT_EFFECTIVE_DPI, &dx, &dy)) &&
                        dx != c->mon.dpi) dpiMoved = true;
                }
                if (dpiMoved) { Log(L"monitor scale changed"); UpdateTray(); Refresh(true); break; }   // (Refresh schedules the minute)
            }
            RenderAll(true);
            for (auto& c : g_clocks) if (c->hwnd && !c->fxHidden) weatherfx::Turn(g_r, c->hwnd);
            ScheduleMinute();
            break;
        case TIMER_MEDIA:   // a paused track's linger time is up: fade the line out
            KillTimer(hwnd, TIMER_MEDIA);
            RenderAll(true);
            break;
        case TIMER_FORCED:   // the forced-effect labels have been up long enough (each new one restarts this timer, so all are over)
            KillTimer(hwnd, TIMER_FORCED);
            for (auto& c : g_clocks) ShowDebugBadge(*c);
            break;
        case TIMER_PLAY:
            PlayDigitsStep();
            break;
        case TIMER_WEATHER:
            if (Paused()) {   // fetched when the displays come back; the timer is re-armed then
                g_weatherDue = true;
                KillTimer(hwnd, TIMER_WEATHER);
                break;
            }
            FetchWeather();
            break;
        case TIMER_WALLPAPER: {   // the wallpaper may have changed: the worker asks Explorer (WM_APP_WALLPAPER)
            KillTimer(hwnd, TIMER_WALLPAPER);
            const ULONGLONG since = g_wallChangeAt ? GetTickCount64() - g_wallChangeAt : kWallpaperFadeMs;
            // Windows names the new image a moment after its new layer appears: the worker keeps asking
            // until then. The image is decoded again only if it is a different one (the Themes folder
            // also changes for other reasons, and then nothing needs decoding).
            RefreshWallpaper(WallpaperRects(), true, g_wallChangeAt && since < 800 ? (DWORD)(800 - since) : 0, kWallpaperSignal);
            break;
        }
        case TIMER_RELOAD: {
            KillTimer(hwnd, TIMER_RELOAD);
            FILETIME ft = IniWriteTime();
            if ((g_iniRetryMs || CompareFileTime(&ft, &g_iniTime) != 0) && ApplySettings()) { Log(L"settings reloaded"); Refresh(true); }
            break;
        }
        case TIMER_REFRESH:
            KillTimer(hwnd, TIMER_REFRESH);
            InvalidateWallpaperInfo();   // a display change, or a background colour set in Settings
            Refresh();
            SettingsWindowReloaded();   // its list of monitors
            break;
        case TIMER_ATTACH:
            KillTimer(hwnd, TIMER_ATTACH);
            EnsureAttached();
            break;
        case TIMER_UPDATE: {   // a day has passed since the last check (not while nothing is visible)
            if (g_s.checkForUpdates && !Paused() && UpdateDue(g_s.updateBeta)) CheckUpdatesNow();
            // Next look: when the next check falls due, not every hour just to find it isn't. At least an
            // hour (a check that is running, failed, or waits for the screen to come back), and at most
            // 6 hours (a timer stands still while the PC sleeps).
            const ULONGLONG wait = UpdateDueInMs(g_s.updateBeta);
            ScheduleUpdates((UINT)std::clamp<ULONGLONG>(wait, kUpdateEveryMs, 6ull * kUpdateEveryMs));
            break;
        }
        case TIMER_HEALTH:
            KillTimer(hwnd, TIMER_HEALTH);
            if (!Attached()) { Log(L"health check: re-attaching"); EnsureAttached(); }
            break;
        case TIMER_COVER:   // windows settled after a foreground change, minimise/restore or move
            KillTimer(hwnd, TIMER_COVER);
            if (UpdateCoverage()) UpdateEffects();
            break;
        }
        return 0;

    case WM_APP_REATTACH:
        SetTimer(hwnd, TIMER_ATTACH, 500, nullptr);
        return 0;
    case WM_APP_COVER:   // the screensaver started or ended: a start on idle comes without a foreground change
        if (g_fxWatching) SetTimer(hwnd, TIMER_COVER, kCoverDebounceMs, nullptr);
        return 0;
    case WM_APP_RELOAD:
        ApplySettings();
        Refresh(true);
        return 0;
    case WM_APP_SETTINGS: {
        SettingsHost host;
        host.ctl = hwnd;
        host.reloadMsg = WM_APP_RELOAD;
        host.monitors = SettingsMonitors;
        host.checkUpdates = CheckUpdatesNow;
        host.playDigits = PlayDigits;
        host.preview = PreviewForSettings;
        host.previewDone = PreviewRelease;
        OpenSettingsWindow(g_inst, host);
        return 0;
    }

    case WM_APP_UPDATE:   // an update check finished (posted from its worker thread)
        if (g_trayAdded && UpdateTakeNotify()) {   // once per newer version
            const UpdateStatus u = UpdateCurrent();
            NOTIFYICONDATAW nid{ sizeof(nid) };
            nid.hWnd = hwnd;
            nid.uID = 1;
            nid.uFlags = NIF_INFO;
            nid.dwInfoFlags = NIIF_USER | NIIF_LARGE_ICON | NIIF_RESPECT_QUIET_TIME;
            nid.hBalloonIcon = g_trayIcon;
            // The tag comes from GitHub: truncate, as swprintf_s would end the process on overflow (64 chars)
            wcsncpy_s(nid.szInfoTitle, UpdateStatusText(u).c_str(), _TRUNCATE);
            wcscpy_s(nid.szInfo, L"Get it from the Overlook icon's menu, or from Settings > General.");
            Shell_NotifyIconW(NIM_MODIFY, &nid);
        }
        SettingsWindowReloaded();
        return 0;
    case WM_APP_WALLPAPER: {   // the wallpaper worker looked (wp: something changed; lp: the requests' tags)
        const bool signal = (lp & kWallpaperSignal) != 0;
        if (!wp && !signal) return 0;
        // After a wallpaper signal: fade to the new colour, timed to end with Windows' own crossfade.
        const ULONGLONG since = signal && g_wallChangeAt ? GetTickCount64() - g_wallChangeAt : kWallpaperFadeMs;
        if (signal) g_wallChangeAt = 0;
        if (wp) for (auto& c : g_clocks) c->darkState = -1;   // a new wallpaper decides afresh
        if (since < kWallpaperFadeMs) g_fadeMs = std::max(250.0, (double)(kWallpaperFadeMs - since));
        RenderAll(true);
        if (g_clocks.empty()) SettingsWindowPreviewDirty();   // (RenderAll does it when there are clocks)
        g_fadeMs = 0;
        return 0;
    }
    case WM_APP_PAINTED:   // an effect's clouds are painted: show it
        UpdateEffects();
        return 0;
    case WM_APP_MEDIA:   // track, playback state or player changed (posted from the media watcher)
        RenderAll(true);
        ScheduleMediaLinger();
        return 0;
    case WM_APP_WEATHER: {   // a fetch finished (posted from the weather worker thread)
        if (wp) {
            WeatherReading w;
            if (WeatherLatest(g_s.weatherCity, w))
                Log(L"weather: %s  %.1f (H %.1f L %.1f) code %d %s, rain %d%%", Private(w.place).c_str(), w.temp, w.high,
                    w.low, w.code, w.isDay ? L"day" : L"night", w.rainChance);
            g_weatherFailures = 0;
            SetTimer(hwnd, TIMER_WEATHER, kWeatherEveryMs, nullptr);
        } else {
            // Offline or a server hiccup: retry after 1, 2, 5, 10, then every 15 minutes. The last
            // reading stays on screen until it is kWeatherStaleSeconds old.
            static const UINT kRetryMin[] = { 1, 2, 5, 10, 15 };
            const UINT delay = kRetryMin[std::min(g_weatherFailures, 4)];
            ++g_weatherFailures;
            Log(L"weather: failed (%s), retrying in %u min", PrivateIn(WeatherLastError(), g_s.weatherCity).c_str(), delay);
            SetTimer(hwnd, TIMER_WEATHER, delay * 60 * 1000, nullptr);
        }
        UpdateFxWatch();   // a sky that now has an effect needs the cover watch (a clear one doesn't)
        RenderAll(true);   // fades in the new reading (or hides a stale one)
        return 0;
    }

    case WM_SETTINGCHANGE:
        if (wp == SPI_SETDESKWALLPAPER) { SetTimer(hwnd, TIMER_WALLPAPER, 1500, nullptr); return 0; }
        if (lp && lstrcmpiW(reinterpret_cast<LPCWSTR>(lp), L"ImmersiveColorSet") == 0) UpdateTray();
        SetTimer(hwnd, TIMER_REFRESH, 500, nullptr);   // (also re-reads "Animation effects" for the weather effects)
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
    case WM_TIMECHANGE:
        if (msg != WM_TIMECHANGE) UpdateTray();   // the tray icon is drawn for the monitors' scales
        if (msg == WM_DISPLAYCHANGE) HideDisplacedClocks();
        SetTimer(hwnd, TIMER_REFRESH, 500, nullptr);
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK) SetPaused(g_displayOff, true);
        else if (wp == WTS_SESSION_UNLOCK) SetPaused(g_displayOff, false);
        else if (wp >= WTS_CONSOLE_CONNECT && wp <= WTS_REMOTE_DISCONNECT) {   // remote or not now
            SetPaused(g_displayOff, g_locked);   // the console display state counts only when local
            UpdateEffects();
        }
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_POWERSETTINGCHANGE) {
            const auto* p = reinterpret_cast<const POWERBROADCAST_SETTING*>(lp);
            if (p && p->PowerSetting == kConsoleDisplayState && p->DataLength >= sizeof(DWORD))
                SetPaused(*reinterpret_cast<const DWORD*>(p->Data) == 0, g_locked);
            else if (p && FxPowerChanged(*p)) UpdateEffects();
            return TRUE;
        }
        if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND) {
            SetTimer(hwnd, TIMER_REFRESH, 1000, nullptr);
            if (!g_s.weatherCity.empty()) SetTimer(hwnd, TIMER_WEATHER, 5000, nullptr);   // let the network come back first
        }
        return TRUE;

    case WM_MEASUREITEM:
        if (wp == 0 && g_menuLook.menu && ((MEASUREITEMSTRUCT*)lp)->CtlType == ODT_MENU) {
            MeasureTrayMenuItem((MEASUREITEMSTRUCT*)lp);
            return TRUE;
        }
        break;
    case WM_DRAWITEM:
        if (wp == 0 && g_menuLook.menu && ((DRAWITEMSTRUCT*)lp)->CtlType == ODT_MENU) {
            DrawTrayMenuItem((DRAWITEMSTRUCT*)lp);
            return TRUE;
        }
        break;
    case WM_APP_TRAY:
        switch (LOWORD(lp)) {
        case WM_CONTEXTMENU:
        case NIN_SELECT:
        case NIN_KEYSELECT:
            ShowTrayMenu();
            break;
        case NIN_BALLOONUSERCLICK:   // the update notification: show what's new
            OpenUrl(UpdatePageUrl(UpdateCurrent()));
            break;
        }
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_SETTINGS: PostMessageW(hwnd, WM_APP_SETTINGS, 0, 0); break;
        case ID_WEATHER_NOW:
            g_weatherFailures = 0;
            if (!g_s.weatherCity.empty()) SetTimer(hwnd, TIMER_WEATHER, kWeatherEveryMs, nullptr);
            FetchWeather();
            break;
        case ID_HIDE:
            SaveBool(L"HideClocks", !g_s.hideClocks);
            PostMessageW(hwnd, WM_APP_RELOAD, 0, 0);
            break;
        case ID_UPDATE: OpenUrl(UpdateDownloadUrl(UpdateCurrent())); break;
        case ID_FORCED:
            if (!ClearForcedEffects(IniPath())) MessageBeep(MB_ICONWARNING);
            PostMessageW(hwnd, WM_APP_RELOAD, 0, 0);
            break;
        case ID_EXIT: DestroyWindow(hwnd); break;
        default:
            if (LOWORD(wp) >= ID_MONITOR && LOWORD(wp) < ID_MONITOR + g_trayMonitors.size()) {
                const TrayMonitor& tm = g_trayMonitors[LOWORD(wp) - ID_MONITOR];
                std::wstring list;
                for (auto& h : SplitList(g_s.hiddenMonitors))
                    if (_wcsicmp(h.c_str(), tm.id.c_str()) != 0) list += (list.empty() ? L"" : L";") + h;
                if (!tm.hidden) list += (list.empty() ? L"" : L";") + tm.id;
                SaveString(L"HiddenMonitors", list);
                PostMessageW(hwnd, WM_APP_RELOAD, 0, 0);
            }
            else if (LOWORD(wp) >= ID_PROFILE && LOWORD(wp) < ID_PROFILE + g_trayProfiles.size()) {
                BackupIniOnce(IniPath());
                if (!SwitchProfile(IniPath(), g_trayProfiles[LOWORD(wp) - ID_PROFILE])) MessageBeep(MB_ICONWARNING);
                PostMessageW(hwnd, WM_APP_RELOAD, 0, 0);
            }
            break;
        }
        return 0;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        UnhookDesktop();
        if (g_powerNotify) { UnregisterPowerSettingNotification(g_powerNotify); g_powerNotify = nullptr; }
        StopFxWatch();
        WTSUnRegisterSessionNotification(hwnd);
        CloseSettingsWindow();
        UpdateTray(true);
        MediaWatchStop();
        StopWallpaperWorker();
        DestroyClocks();
        g_ctl = nullptr;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace app

// What Overlook was started with. Switches are whole arguments: a folder called "my--exit" isn't one.
struct CommandLine {
    std::vector<std::wstring> args;
    CommandLine() {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        for (int i = 1; argv && i < argc; ++i) args.push_back(argv[i]);
        if (argv) LocalFree(argv);
    }
    bool Has(const wchar_t* name) const { return std::find(args.begin(), args.end(), name) != args.end(); }
    // The path after a switch, up to the next one. (One with spaces works without quotes too.)
    std::wstring After(const wchar_t* name) const {
        std::wstring out;
        auto it = std::find(args.begin(), args.end(), name);
        while (it != args.end() && ++it != args.end()) {
            if (*it == L"--light") continue;   // (it takes no path)
            if (it->rfind(L"--", 0) == 0) break;
            out += L" " + *it;
        }
        return TrimArg(out);
    }
};

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    g_inst = inst;
    // DLLs loaded by name from here on (by Windows' components too) come from System32 only, as the imported ones
    // do (build.cmd): never from the exe's own folder, often Downloads. A full path still works.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);
    const CommandLine cmd;
    const bool exitCmd = cmd.Has(L"--exit"), settingsCmd = cmd.Has(L"--settings");
    HWND saverParent = nullptr;
    if (const wchar_t mode = SaverMode(saverParent)) {   // a screensaver run: its own process, no mutex
        // ExitProcess, not return: as with the clock, a media watcher left running must not see its globals destroyed.
        ExitProcess((UINT)(mode == L'c' ? SaverConfigure() : RunScreensaver(mode, saverParent)));
    }
    if (cmd.Has(L"--ini-test")) {   // --ini-test <folder>: Overlook.ini round trips
        const std::wstring dir = cmd.After(L"--ini-test");
        return RunIniTest(dir.empty() ? DataDir() : dir);
    }
    if (cmd.Has(L"--update-test")) {   // --update-test <folder>: version and JSON checks
        const std::wstring dir = cmd.After(L"--update-test");
        return RunUpdateTest(dir.empty() ? DataDir() : dir);
    }
    if (cmd.Has(L"--settings-shot")) {   // --settings-shot <folder> [--light] [--wallpaper <image>]: the settings window's pages as PNGs
        std::wstring dir = cmd.After(L"--settings-shot");
        const std::wstring wall = cmd.After(L"--wallpaper");   // the preview's backdrop: this image
        const bool light = cmd.Has(L"--light");
        if (dir.empty()) dir = DataDir();
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        int rc;
        {
            ClockRenderer r;   // local: released before CoUninitialize
            g_shotWallpaper = wall;
            g_shotRenderer = r.Init() ? &r : nullptr;
            rc = RunSettingsShot(dir, light, PreviewForShot);
            g_shotRenderer = nullptr;
        }
        CoUninitialize();
        return rc;
    }
    if (cmd.Has(L"--weather-test")) {
        const std::wstring dir = cmd.After(L"--weather-test");
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const int rc = RunWeatherTest(dir);
        CoUninitialize();
        return rc;
    }
    if (const auto demo = std::find(cmd.args.begin(), cmd.args.end(), L"--demo"); demo != cmd.args.end()) {   // --demo <folder> <dark image> <light image>
        if (cmd.args.end() - demo < 4) return 1;
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        return RunDemo(demo[1], demo[2], demo[3]);   // (COM stays up: g_r is released at exit)
    }
    if (cmd.Has(L"--preview")) {   // --preview <folder> [--wallpaper <image>]: draw over this image instead
        std::wstring dir = cmd.After(L"--preview");
        const std::wstring wall = cmd.After(L"--wallpaper");
        if (dir.empty()) dir = DataDir();
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const int rc = RunPreview(dir, wall);
        CoUninitialize();
        return rc;
    }

    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // Already running: --exit closes it, --settings opens its settings window, a plain launch
        // reloads its settings.
        if (HWND other = FindWindowW(kCtlClass, nullptr)) {
            if (settingsCmd) AllowSetForegroundWindow(ASFW_ANY);
            // --exit waits (up to 5 s) until the clock has gone, so a launch straight after it
            // (--exit, then --settings) starts a new clock instead of talking to the one closing.
            DWORD pid = 0;
            GetWindowThreadProcessId(other, &pid);
            HANDLE proc = exitCmd && pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
            PostMessageW(other, exitCmd ? WM_CLOSE : settingsCmd ? WM_APP_SETTINGS : WM_APP_RELOAD, 0, 0);
            if (proc) { WaitForSingleObject(proc, 5000); CloseHandle(proc); }
        }
        return 0;
    }
    if (exitCmd) return 0;

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool unread = false;
    g_s = LoadSettingsAtStart(&unread);
    g_logEnabled = g_s.log;
    g_logPrivate = g_s.logPrivate;
    g_iniTime = IniWriteTime();
    LogHeader();
    if (g_s.debugMode) Log(L"debug mode on");
    if (!unread) {
        NewSettingsStart();
        if (NewDefaultsStart()) {
            Log(L"text opacity: the old defaults became the new ones");
            g_s = LoadSettingsAtStart();
            g_iniTime = IniWriteTime();
        }
    }
    {   // an installed Overlook.scr follows the exe through updates (a copy in use is tried again next start)
        DWORD err = 0;
        const SaverSync sync = SyncSaverCopy(false, &err);
        if (sync == SaverSync::Copied) Log(L"Overlook.scr updated");
        else if (sync == SaverSync::Failed) Log(L"Overlook.scr could not be updated (error %lu)", err);
    }
    if (!g_r.Init()) {
        Log(L"renderer init failed");
        MessageBoxW(nullptr, L"Overlook could not initialise Direct2D/DirectWrite or load its fonts.", L"Overlook", MB_ICONERROR);
        return 1;
    }
    if (!unread && g_s.startWithWindows != IsAutostartEnabled()) SetAutostart(g_s.startWithWindows);

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = CtlProc;
    wc.lpszClassName = kCtlClass;
    RegisterClassExW(&wc);
    wc.lpfnWndProc = ClockProc;
    wc.lpszClassName = kClockClass;
    RegisterClassExW(&wc);

    // Hidden top-level window: receives TaskbarCreated, setting/display/power broadcasts and tray messages.
    g_ctl = CreateWindowExW(WS_EX_TOOLWINDOW, kCtlClass, L"Overlook", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(g_ctl, g_msgTaskbarCreated, MSGFLT_ALLOW, nullptr);
    StartWallpaperWorker(g_ctl, WM_APP_WALLPAPER);   // before the first frame: it waits for the worker's answers
    weatherfx::PaintInBackground(g_ctl, WM_APP_PAINTED);
    if (unread) RetrySettings();   // the defaults until then
    // Display on/off (sends the current state right away) and lock/unlock: pause while unseen.
    g_powerNotify = RegisterPowerSettingNotification(g_ctl, &kConsoleDisplayState, DEVICE_NOTIFY_WINDOW_HANDLE);
    WTSRegisterSessionNotification(g_ctl, NOTIFY_FOR_THIS_SESSION);
    UpdateTray();
    UpdateInit(g_s.checkForUpdates, g_s.updateBeta);   // a newer release seen earlier is in the tray menu at once
    ScheduleUpdates(kUpdateFirstMs);
    Refresh();   // (starts the media watcher if wanted)
    if (settingsCmd) PostMessageW(g_ctl, WM_APP_SETTINGS, 0, 0);
    if (!g_s.weatherCity.empty()) {   // a cached reading (if recent) is already shown; refresh it now
        SetTimer(g_ctl, TIMER_WEATHER, kWeatherEveryMs, nullptr);
        FetchWeather();
    }

    // Event-driven watches (no polling):
    //  - the settings folder, so saved .ini edits apply without restarting;
    //  - Explorer's Themes folder, rewritten whenever the wallpaper changes (slideshow
    //    changes are not always broadcast as WM_SETTINGCHANGE).
    wchar_t appData[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    const std::wstring themesDir = std::wstring(appData) + L"\\Microsoft\\Windows\\Themes";
    HANDLE watches[2] = {
        FindFirstChangeNotificationW(DataDir().c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME),
        FindFirstChangeNotificationW(themesDir.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME),
    };
    const UINT_PTR watchTimers[2] = { TIMER_RELOAD, TIMER_WALLPAPER };
    const UINT watchDelays[2] = { 300, 1500 };   // debounce: a wallpaper change writes several files
    HANDLE active[2]; int activeIdx[2]; DWORD nActive = 0;
    for (int i = 0; i < 2; ++i)
        if (watches[i] != INVALID_HANDLE_VALUE) { active[nActive] = watches[i]; activeIdx[nActive++] = i; }
    MSG m;
    for (;;) {
        DWORD r = MsgWaitForMultipleObjectsEx(nActive, active, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (r < WAIT_OBJECT_0 + nActive) {
            const DWORD k = r - WAIT_OBJECT_0;
            const int i = activeIdx[k];
            if (g_ctl) SetTimer(g_ctl, watchTimers[i], watchDelays[i], nullptr);
            if (!FindNextChangeNotification(watches[i])) {
                // The folder went away (deleted, renamed, a drive that was removed): the handle would stay
                // signalled and this loop would spin. Stop watching it.
                Log(L"watch %d failed (%lu); no longer watched", i, GetLastError());
                FindCloseChangeNotification(watches[i]);
                watches[i] = INVALID_HANDLE_VALUE;
                for (DWORD j = k + 1; j < nActive; ++j) { active[j - 1] = active[j]; activeIdx[j - 1] = activeIdx[j]; }
                --nActive;
            }
        } else if (r == WAIT_FAILED) {
            Sleep(50);   // (practically never; without a pause this loop would spin)
        }
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) {
                for (HANDLE h : watches) if (h != INVALID_HANDLE_VALUE) FindCloseChangeNotification(h);
                ReleaseMutex(mutex);
                // End here rather than return: a weather or update check, or a media watcher that didn't stop,
                // may still be running on its own thread, and the CRT's static destructors would free the
                // globals it uses (and release g_r's COM objects after COM was shut down).
                ExitProcess((UINT)m.wParam);
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
}
