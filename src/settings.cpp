#include "settings.h"
#include "inifile.h"
#include "newsettings.h"
#include "strutil.h"
#include <algorithm>
#include <cmath>
#include <shellapi.h>
#include <shlobj.h>
#include <cstdio>
#include <cstdarg>
#include <cwchar>
#include <cwctype>
#include <map>
#include <mutex>
#include <vector>

bool g_logEnabled = false;
bool g_logPrivate = false;

static const wchar_t* kSection = L"Clock";
static const wchar_t kMonitorPrefix[] = L"Monitor ";   // [Monitor <spec>] override sections

namespace {
struct Src { const IniDoc& doc; std::wstring section; };   // where a key is read from
}
static const wchar_t* kRunKey  = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunName = L"Overlook";
static const wchar_t* kOldName = L"DesktopClock";   // the app's name before it became Overlook

std::wstring ExePath() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
    return std::wstring(buf, n);
}

std::wstring ExeDir() {
    std::wstring p = ExePath();
    size_t s = p.find_last_of(L"\\/");
    return s == std::wstring::npos ? L"." : p.substr(0, s);
}

// In the settings folder: beside the exe, or in %APPDATA%\Overlook when the exe's folder can't be written.
// Started from either, it reads the same Overlook.ini as the exe (DataDir works out to that folder).
std::wstring SaverPath() { return ExeBase() + L".scr"; }

SaverSync SyncSaverCopy(bool create, DWORD* error) { return SyncSaverCopy(ExePath(), SaverPath(), create, error); }

SaverSync SyncSaverCopy(const std::wstring& exe, const std::wstring& scr, bool create, DWORD* error) {
    if (_wcsicmp(exe.c_str(), scr.c_str()) == 0) return SaverSync::Current;   // running as the .scr itself
    WIN32_FILE_ATTRIBUTE_DATA e{}, s{};
    if (!GetFileAttributesExW(exe.c_str(), GetFileExInfoStandard, &e)) { if (error) *error = GetLastError(); return SaverSync::Failed; }
    const bool have = GetFileAttributesExW(scr.c_str(), GetFileExInfoStandard, &s) != 0;
    if (!have && !create) return SaverSync::Current;
    if (have && s.nFileSizeHigh == e.nFileSizeHigh && s.nFileSizeLow == e.nFileSizeLow &&
        CompareFileTime(&s.ftLastWriteTime, &e.ftLastWriteTime) == 0)
        return SaverSync::Current;
    // (a read-only exe gives a read-only copy, which the next refresh couldn't overwrite)
    if (have && (s.dwFileAttributes & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(scr.c_str(), s.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
    if (!CopyFileW(exe.c_str(), scr.c_str(), FALSE)) { if (error) *error = GetLastError(); return SaverSync::Failed; }
    return SaverSync::Copied;
}

static bool CanWriteIn(const std::wstring& dir) {
    const std::wstring probe = dir + L"\\Overlook.write-test.tmp";
    HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    CloseHandle(h);
    return true;
}

// The exe's file name without ".exe" (normally "Overlook").
static std::wstring ExeStem() {
    std::wstring p = ExePath();
    const size_t slash = p.find_last_of(L"\\/");
    if (slash != std::wstring::npos) p = p.substr(slash + 1);
    const size_t dot = p.find_last_of(L'.');
    return dot == std::wstring::npos ? p : p.substr(0, dot);
}

// The profiles that aren't in use are files in "<name> profiles" beside "<name>.ini".
static std::wstring ProfilesDir(const std::wstring& ini) {
    const size_t slash = ini.find_last_of(L"\\/"), dot = ini.find_last_of(L'.');
    const bool ext = dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash);
    return (ext ? ini.substr(0, dot) : ini) + L" profiles";
}

static void AddProfileFiles(const std::wstring& dir, std::vector<std::wstring>& names) {
    WIN32_FIND_DATAW f;
    HANDLE h = FindFirstFileW((dir + L"\\*.ini").c_str(), &f);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        std::wstring n = f.cFileName;
        if ((f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || n.size() < 5 || _wcsicmp(n.c_str() + n.size() - 4, L".ini") != 0) continue;
        n.resize(n.size() - 4);
        if (ValidProfileName(n)) names.push_back(n);
    } while (FindNextFileW(h, &f));
    FindClose(h);
}

// Portable by default: the settings, log and caches sit beside the exe. When that folder can't be
// written (Program Files without admin rights), they go to %APPDATA%\Overlook instead, and an
// Overlook.ini shipped beside the exe is copied there once as the starting point.
std::wstring DataDir() {
    static const std::wstring dir = [] {
        const std::wstring exe = ExeDir();
        if (CanWriteIn(exe)) return exe;
        PWSTR p = nullptr;
        std::wstring d;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &p))) d = std::wstring(p) + L"\\Overlook";
        CoTaskMemFree(p);
        if (d.empty()) return exe;
        CreateDirectoryW(d.c_str(), nullptr);
        const std::wstring ini = L"\\" + ExeStem() + L".ini";
        if (CopyFileW((exe + ini).c_str(), (d + ini).c_str(), TRUE)) {   // TRUE: never overwrite
            const std::wstring from = ProfilesDir(exe + ini), to = ProfilesDir(d + ini);
            std::vector<std::wstring> names;
            AddProfileFiles(from, names);
            if (!names.empty()) CreateDirectoryW(to.c_str(), nullptr);
            for (auto& n : names) CopyFileW((from + L"\\" + n + L".ini").c_str(), (to + L"\\" + n + L".ini").c_str(), TRUE);
        }
        return d;
    }();
    return dir;
}

bool SettingsMovedToAppData() { return _wcsicmp(DataDir().c_str(), ExeDir().c_str()) != 0; }

std::wstring ExeBase() { return DataDir() + L"\\" + ExeStem(); }

std::wstring IniPath() { return ExeBase() + L".ini"; }

void Log(const wchar_t* fmt, ...) {
    if (!g_logEnabled) return;
    wchar_t msg[1024];
    va_list ap; va_start(ap, fmt);
    _vsnwprintf_s(msg, _TRUNCATE, fmt, ap);
    va_end(ap);
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t line[1200];
    int n = swprintf_s(line, L"%04u-%02u-%02u %02u:%02u:%02u.%03u  %s\r\n", st.wYear, st.wMonth, st.wDay,
                       st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
    const std::wstring path = ExeBase() + L".log";
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    // Two files at most: past kLogMax the log becomes Overlook.log.1 (replacing the older one).
    constexpr LONGLONG kLogMax = 1024 * 1024;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(h, &size) && size.QuadPart > kLogMax) {
        CloseHandle(h);
        MoveFileExW(path.c_str(), (path + L".1").c_str(), MOVEFILE_REPLACE_EXISTING);
        h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_ALWAYS, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
    }
    int bytes = WideCharToMultiByte(CP_UTF8, 0, line, n, nullptr, 0, nullptr, nullptr);
    std::vector<char> u8(bytes);
    WideCharToMultiByte(CP_UTF8, 0, line, n, u8.data(), bytes, nullptr, nullptr);
    DWORD w; WriteFile(h, u8.data(), bytes, &w, nullptr);
    CloseHandle(h);
}

// Names are numbered in the order they come up. Nothing in the log is worked out from the name itself: a short hash
// and its length told most of the world's cities apart, so trying them all gave the name away.
static std::wstring Mask(const std::wstring& s, const wchar_t* what, const std::wstring& ext) {
    if (!g_logEnabled) return {};   // (nothing is written, so nothing to remember)
    static std::mutex mu;
    static auto& seen = *new std::map<std::wstring, size_t>;   // never freed: a thread may still log while the app ends
    size_t n;
    {
        std::lock_guard<std::mutex> lk(mu);
        n = seen.try_emplace(s, seen.size() + 1).first->second;
    }
    return std::wstring(L"<") + what + L" " + std::to_wstring(n) + (ext.empty() ? L"" : L" ") + ext + L">";
}

std::wstring Private(const std::wstring& s) {
    return g_logPrivate || s.empty() ? s : Mask(s, L"private", {});
}

std::wstring PrivatePath(const std::wstring& path, const wchar_t* what) {
    if (g_logPrivate || path.empty()) return path;
    const size_t dot = path.find_last_of(L'.'), slash = path.find_last_of(L"\\/");
    const bool hasExt = dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash) && path.size() - dot <= 6;
    return Mask(path, what, hasExt ? path.substr(dot) : std::wstring());
}

std::wstring PrivateIn(const std::wstring& text, const std::wstring& secret) {
    if (g_logPrivate || secret.empty()) return text;
    std::wstring out = text;
    const std::wstring masked = Mask(secret, L"private", {});
    for (size_t at = out.find(secret); at != std::wstring::npos; at = out.find(secret, at + masked.size()))
        out.replace(at, secret.size(), masked);
    return out;
}

static const wchar_t kDefaultIni[] =
L"; Overlook settings. Saved changes are picked up automatically.\r\n"
L"; The common ones are also in the settings window (tray menu > Settings...), which edits this file in place.\r\n"
L"; Sizes are in DIPs (device-independent pixels; 1 DIP = 2 physical pixels at 200% scaling).\r\n"
L"\r\n"
L"[Clock]\r\n"
L"; Which monitor(s): all, or a comma separated list of primary | top | bottom | left | right |\r\n"
L";   1,2,... | \\\\.\\DISPLAY2 | part of the monitor's name. Example: top,primary\r\n"
L"Monitor=all\r\n"
L"; Where on the screen: top (default: centred, as high as VerticalPosition says), centre (the middle of the screen),\r\n"
L"; or a corner: top-left, top-right, bottom-left, bottom-right. In a corner the clock is smaller, with the date and\r\n"
L"; the weather under the time; the sizes below are scaled together.\r\n"
L"Position=top\r\n"
L"; Centre of the date+time block from the top, as % of the monitor's height (its width on a portrait monitor)\r\n"
L"; (only with Position=top)\r\n"
L"VerticalPosition=16.5\r\n"
L"; Horizontal nudge in DIPs (+ = right)\r\n"
L"HorizontalOffset=0\r\n"
L"\r\n"
L"; Font sizes (em size, DIPs). Time is ~4.5x the date.\r\n"
L"TimeSize=145\r\n"
L"DateSize=32\r\n"
L"; Space between the date baseline and the top of the time digits (DIPs)\r\n"
L"Gap=25\r\n"
L"; Letter spacing in % of the font size (negative = tighter)\r\n"
L"TimeLetterSpacing=-2\r\n"
L"DateLetterSpacing=0\r\n"
L"\r\n"
L"; Colour (#RRGGBB) and opacity (%)\r\n"
L"Color=#FFFFFF\r\n"
L"Opacity=90\r\n"
L"; Auto-contrast: sample the wallpaper behind the clock and use DarkColor when it is bright\r\n"
L"AutoContrast=1\r\n"
L"DarkColor=#1A1A1A\r\n"
L"; Perceived lightness (0-100) of the wallpaper above which DarkColor is used\r\n"
L"BrightThreshold=60\r\n"
L"; Tint the text toward the wallpaper's colour behind it, like macOS (0 = neutral, 100 = strong)\r\n"
L"Tint=35\r\n"
L"\r\n"
L"; Soft shadow for legibility\r\n"
L"Shadow=1\r\n"
L"ShadowOpacity=30\r\n"
L"ShadowBlur=6\r\n"
L"ShadowOffsetY=1\r\n"
L"; How it is drawn: layers = a tight edge and a soft glow, each sized to its line; single = one blur for all lines;\r\n"
L"; auto = layers, or single where the three values above were changed\r\n"
L"ShadowStyle=auto\r\n"
L"; Where the wallpaper makes the text hard to read (bright patches under light text, dark ones under dark\r\n"
L"; text, weather effects' clouds), strengthen the shadow, if it is on, as much as needed. The opacity always stays as set here.\r\n"
L"AdaptiveLegibility=1\r\n"
L"\r\n"
L"; Weather line under the time, from Open-Meteo (free, no account). Leave WeatherCity empty to turn it off.\r\n"
L"; The city name (e.g. Lisbon, \"Porto, PT\", or a postcode) is looked up once; the coordinates are\r\n"
L"; sent to open-meteo.com every 30 minutes.\r\n"
L"WeatherCity=\r\n"
L"; C or F\r\n"
L"WeatherUnits=C\r\n"
L"WeatherSize=28\r\n"
L"; Space between the time and the weather line (DIPs)\r\n"
L"WeatherGap=35\r\n"
L"; Show the chance of rain when it reaches RainThreshold % within the next RainHours hours\r\n"
L"RainThreshold=30\r\n"
L"RainHours=6\r\n"
L"; Weather effects: abstract clouds, fog, rain and snow over the wallpaper, below the clock and icons (needs WeatherCity)\r\n"
L"WeatherEffects=0\r\n"
L"; How opaque the shapes get, %\r\n"
L"WeatherEffectsOpacity=40\r\n"
L"; Soft glows in the sky during thunderstorms\r\n"
L"WeatherEffectsLightning=1\r\n"
L"; Seconds from one flash to the next, on average (6 to 60; they are never less than 6 seconds apart)\r\n"
L"WeatherEffectsLightningEvery=13\r\n"
L"; Show a sun on clear days, and a moon and stars on clear nights (0 = a clear sky shows nothing)\r\n"
L"WeatherEffectsSun=1\r\n"
L"; How the effects are drawn: smooth, or paper (flat cut-out shapes)\r\n"
L"WeatherEffectsStyle=smooth\r\n"
L"; Always show one effect instead of the real weather: sun, moon, clouds-light, clouds, clouds-heavy, fog,\r\n"
L"; rain-light, rain, rain-heavy, sleet, thunder, hail, snow-light, snow or snow-heavy (empty = the real weather)\r\n"
L"WeatherEffectsForce=\r\n"
L"; Effects pause on battery and in a Remote Desktop session (every frame crosses the network) unless these are 1\r\n"
L"WeatherEffectsOnBattery=0\r\n"
L"WeatherEffectsOverRemote=0\r\n"
L"; Show the weather line (ShowWeather=0 in a [Monitor ...] section hides it on that monitor)\r\n"
L"ShowWeather=1\r\n"
L"; Today's high and low on it (0 = only the temperature now, and the extras)\r\n"
L"HighLow=1\r\n"
L"; Extras, each shown only when it matters:\r\n"
L";   \"feels 12°\" when the apparent temperature differs by FeelsLikeDiff degrees or more\r\n"
L"FeelsLike=1\r\n"
L"FeelsLikeDiff=2\r\n"
L";   wind speed and direction from WindThreshold (km/h, or mph with WeatherUnits=F)\r\n"
L"Wind=1\r\n"
L"WindThreshold=20\r\n"
L";   the next sunrise or sunset when it is less than SunHours away (0 = always)\r\n"
L"SunTimes=1\r\n"
L"SunHours=3\r\n"
L"; On a busy day the line may take up to WeatherMaxWidth % of the time's width; beyond that the extras\r\n"
L"; give way in this order: sunrise/sunset, wind, UV, air, feels-like, rain\r\n"
L"WeatherMaxWidth=150\r\n"
L";   \"UV 7\" from UVThreshold; \"Air poor\" and worse (European index, US index with WeatherUnits=F)\r\n"
L"UV=1\r\n"
L"UVThreshold=6\r\n"
L"AirQuality=1\r\n"
L"\r\n"
L"; Now-playing line under the weather, from Windows' media controls.\r\n"
L"; After playback pauses it dims to NowPlayingPausedOpacity % and stays NowPlayingLinger seconds.\r\n"
L"NowPlaying=1\r\n"
L"; Apps it listens to, by name (part of the app's id, case and spaces ignored). Videos in a browser\r\n"
L"; are left out unless you add the browser (e.g. chrome, msedge, firefox); all = every app.\r\n"
L"NowPlayingApps=Spotify, Apple Music, iTunes, TIDAL, Deezer, Amazon Music, Qobuz, YouTube Music, Pandora, foobar2000, MusicBee, AIMP, Winamp, Plexamp, Cider\r\n"
L"; What the line says: title-artist (the song first), artist-title, title or artist (one alone)\r\n"
L"NowPlayingText=title-artist\r\n"
L"; A longer line is cut at NowPlayingMaxWidth % of the time's width (and always at the screen's edge)\r\n"
L"NowPlayingMaxWidth=150\r\n"
L"NowPlayingLinger=60\r\n"
L"NowPlayingPausedOpacity=60\r\n"
L"; The weather and now-playing lines' opacity, % of Opacity (below 100 the time stands out more)\r\n"
L"SecondaryOpacity=80\r\n"
L"\r\n"
L"; OLED care, usually set in a [Monitor ...] section for the OLED only:\r\n"
L";   PixelShift moves the clock along a slow loop, 1 px every 10 minutes, within PixelShiftRange px\r\n"
L"PixelShift=0\r\n"
L"PixelShiftRange=4\r\n"
L";   NightDim lowers the opacity to NightOpacity between sunset and sunrise (from the weather data,\r\n"
L";   or NightStart-NightEnd when the weather line is off)\r\n"
L"NightDim=0\r\n"
L"NightOpacity=45\r\n"
L"NightStart=20:00\r\n"
L"NightEnd=07:00\r\n"
L"\r\n"
L"; Screensaver (copy Overlook.exe to Overlook.scr and install it): black (default), or each monitor's\r\n"
L"; wallpaper darkened by ScreensaverWallpaperDim % (0-90). Can differ per monitor.\r\n"
L"ScreensaverBackground=black\r\n"
L"ScreensaverWallpaperDim=50\r\n"
L"; How the screensaver's clock moves to spare OLED screens: both (default: up, down and sideways),\r\n"
L"; vertical (only slowly up and down), or off (still).\r\n"
L"ScreensaverDrift=both\r\n"
L"; Minutes between its steps (1-60); each step is at most about 1% of the screen.\r\n"
L"ScreensaverDriftMinutes=5\r\n"
L"; Where its clock sits: centre (default), top (at VerticalPosition), top-left, top-right, bottom-left,\r\n"
L"; bottom-right, or desktop (where the desktop clock sits: Position, VerticalPosition, HorizontalOffset).\r\n"
L"; The drift moves it around that spot, never off the screen.\r\n"
L"ScreensaverPosition=centre\r\n"
L"; Show the clock in the screensaver on monitors whose desktop clock is hidden (HideClocks, the tray\r\n"
L"; menu's monitor list, or Show=0); 0 leaves those monitors black. App-wide.\r\n"
L"ScreensaverHiddenMonitors=1\r\n"
L"\r\n"
L"; How long the change takes when the time changes, in milliseconds (0 = instant)\r\n"
L"TransitionMs=500\r\n"
L"; How the text that changes does it, on every line: roll (the old one moves up and out, the new one comes in\r\n"
L"; from below), or fade (into each other). With Windows' Animation effects off it fades.\r\n"
L"TransitionStyle=roll\r\n"
L"\r\n"
L"; 24-hour clock (0 = 12-hour)\r\n"
L"Hour24=1\r\n"
L"; Pad the hour with a zero (07:05 instead of 7:05)\r\n"
L"LeadingZero=1\r\n"
L"; Show AM/PM in 12-hour mode\r\n"
L"ShowAmPm=0\r\n"
L"; Date picture, Windows format: dddd=weekday, ddd=short weekday, MMMM=month, MMM=short month, d/dd=day, yyyy=year\r\n"
L"DateFormat=dddd, MMMM d\r\n"
L"; Language for day/month names (e.g. en-US, en-GB, pt-PT)\r\n"
L"DateLocale=en-US\r\n"
L"; Optional OpenType features, comma separated (e.g. ss01, cv08)\r\n"
L"TimeFeatures=\r\n"
L"DateFeatures=\r\n"
L"\r\n"
L"; Start with Windows (HKCU Run key). Also in the settings window (Clock).\r\n"
L"StartWithWindows=0\r\n"
L"; Notification-area icon with Hide clocks / Settings / Refresh weather / Exit\r\n"
L"TrayIcon=1\r\n"
L"; Once a day, ask GitHub whether a newer release exists (one anonymous request to api.github.com).\r\n"
L"; A newer one shows in the tray menu and on the settings window's General page; nothing is installed.\r\n"
L"CheckForUpdates=1\r\n"
L"; stable, or beta to be told about pre-releases (vX.Y.Z-beta.N) too\r\n"
L"UpdateChannel=stable\r\n"
L"; Hide every clock (also from the tray menu). Show=0 in a [Monitor ...] section also hides one monitor's clock.\r\n"
L"HideClocks=0\r\n"
L"; Monitors whose clock is switched off in the tray menu, by name, separated by ;\r\n"
L"HiddenMonitors=\r\n"
L"; The name of the profile in use: this file holds its settings. The others are in the folder \"Overlook profiles\";\r\n"
L"; switch in Settings > General or from the tray menu\r\n"
L"Profile=Default\r\n"
L"; Write Overlook.log in the settings folder\r\n"
L"Log=0\r\n"
L"; Write wallpaper names, track titles and the weather place in full (otherwise they are masked in the log)\r\n"
L"LogPrivate=0\r\n"
L"\r\n"
L"; Per-monitor overrides: a [Monitor <which>] section (same names as Monitor=) can set any key above\r\n"
L"; except Monitor, WeatherCity, WeatherUnits, RainHours, WeatherEffectsOnBattery, WeatherEffectsOverRemote,\r\n"
L"; NowPlayingApps, StartWithWindows, TrayIcon, CheckForUpdates, UpdateChannel,\r\n"
L"; HideClocks, HiddenMonitors, Profile, ScreensaverHiddenMonitors, Log and LogPrivate.\r\n"
L"; For example:\r\n"
L";\r\n"
L"; [Monitor primary]\r\n"
L"; VerticalPosition=30\r\n"
L"; ShowWeather=0\r\n"
L"; PixelShift=1\r\n"
L"; NightDim=1\r\n";

void WriteDefaultIni(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    // UTF-16LE with BOM: the format GetPrivateProfileString/WritePrivateProfileString handle natively.
    const WORD bom = 0xFEFF;
    const DWORD size = (DWORD)(wcslen(kDefaultIni) * sizeof(wchar_t));
    DWORD w = 0;
    const bool ok = WriteFile(h, &bom, sizeof(bom), &w, nullptr) && w == sizeof(bom) && WriteFile(h, kDefaultIni, size, &w, nullptr) && w == size;
    CloseHandle(h);
    if (!ok) DeleteFileW(path.c_str());   // a full disk: the next start writes it whole, instead of keeping half of it
}

// ---- profiles
//
// Overlook.ini always holds the profile in use, under the name in its Profile= key, so nothing else has to know about
// profiles: the clock, the tray menu, the screensaver and an editor all work on that one file. Switching first puts
// it in the folder under its name, then brings the other one in and takes that one's file out of the folder; if a step
// fails, nothing is lost. So a file in the folder under the name in use is another profile's: ProfileInUse.

// The keys that stay as they are when the profile changes: what the General page and the debug menu set.
static bool StaysOnSwitch(const std::wstring& key) {
    static const wchar_t* const kGeneral[] = { L"Monitor", L"StartWithWindows", L"TrayIcon", L"CheckForUpdates", L"UpdateChannel",
                                               L"HideClocks", L"HiddenMonitors", L"Log", L"LogPrivate" };
    for (auto* k : kGeneral) if (_wcsicmp(k, key.c_str()) == 0) return true;
    return _wcsnicmp(key.c_str(), L"Debug", 5) == 0;
}

static std::wstring ProfileFile(const std::wstring& ini, const std::wstring& name) { return ProfilesDir(ini) + L"\\" + name + L".ini"; }

static bool SameName(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;   // as file names compare
}

static bool SaveProfile(const std::wstring& ini, const std::wstring& name, const std::vector<char>& bytes) {
    CreateDirectoryW(ProfilesDir(ini).c_str(), nullptr);   // no-op if it exists
    return WriteFileReplace(ProfileFile(ini, name), bytes);
}

// Saving over Overlook.ini failed: takes back the file SaveProfile just wrote for the profile in use, or each try would
// leave one more profile. Only while Overlook.ini still holds what was put in that file.
static void TakeBackProfile(const std::wstring& ini, const std::wstring& name, const std::vector<char>& bytes) {
    std::vector<char> still;
    if (!bytes.empty() && ReadFileBytes(ini, still) && still == bytes) DeleteFileW(ProfileFile(ini, name).c_str());
}

bool ValidProfileName(const std::wstring& name) {
    if (name.empty() || name.size() > kProfileNameMax || name != Trim(name) || name.back() == L'.') return false;
    for (wchar_t c : name) if (c < 32 || wcschr(L"\\/:*?\"<>|;", c)) return false;   // (; starts a comment in an ini)
    const std::wstring stem = Trim(name.substr(0, name.find(L'.')));   // Windows' device names, also with an extension
    for (auto* d : { L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$" }) if (_wcsicmp(stem.c_str(), d) == 0) return false;
    if (stem.size() == 4 && (_wcsnicmp(stem.c_str(), L"COM", 3) == 0 || _wcsnicmp(stem.c_str(), L"LPT", 3) == 0) &&
        wcschr(L"0123456789\u00B9\u00B2\u00B3", stem[3])) return false;
    return true;
}

bool ProfileHasFile(const std::wstring& ini, const std::wstring& name) {
    return GetFileAttributesW(ProfileFile(ini, name).c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring ProfileInUse(const IniDoc& doc, const std::wstring& ini) {
    std::wstring v;
    // (A hand-edited name never leads out of the folder. No name: a file from before there were profiles.)
    if (!doc.Get(kSection, L"Profile", v) || !ValidProfileName(v = Trim(v))) v = Settings().profile;
    // The folder has a profile of that name already: this file was put back over another one (an old copy, say), or its
    // name was typed. It gets a name of its own: under that one it would replace the profile at the next switch.
    return ProfileHasFile(ini, v) ? FreeProfileName(ini, v, v, 2) : v;
}

std::vector<std::wstring> ListProfiles(const std::wstring& ini, const std::wstring& inUse) {
    std::vector<std::wstring> files, names{ inUse };
    AddProfileFiles(ProfilesDir(ini), files);
    for (auto& n : files) if (!SameName(n, inUse)) names.push_back(n);
    std::sort(names.begin(), names.end(), [](const std::wstring& a, const std::wstring& b) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, a.c_str(), -1, b.c_str(), -1,
                               nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
    return names;
}

std::wstring FreeProfileName(const std::wstring& ini, const std::wstring& inUse, const std::wstring& base, int first) {
    const auto names = ListProfiles(ini, inUse);
    for (int n = first;; ++n) {
        const std::wstring end = n == 1 ? L"" : L" " + std::to_wstring(n);
        const std::wstring name = Trim(base.substr(0, kProfileNameMax - end.size())) + end;   // (a longer one couldn't be chosen)
        if (std::none_of(names.begin(), names.end(), [&](const std::wstring& x) { return SameName(x, name); })) return name;
    }
}

void CopyGeneral(const IniDoc& from, IniDoc& to, const IniDoc* since) {
    size_t n = 0;
    const KeyDef* keys = SettingKeys(&n);
    for (size_t i = 0; i < n; ++i) {
        if (!StaysOnSwitch(keys[i].name)) continue;
        std::wstring v, was;
        const bool has = from.Get(kSection, keys[i].name, v);
        if (since && since->Get(kSection, keys[i].name, was) == has && was == v) continue;
        if (has) to.Set(kSection, keys[i].name, v);
        else to.Remove(kSection, keys[i].name);
    }
}

bool SwitchProfile(const std::wstring& ini, const std::wstring& name) {
    IniDoc now, next;
    std::vector<char> raw;
    now.Load(ini, &raw);
    if (now.Unread() || !ValidProfileName(name)) return false;
    const std::wstring inUse = ProfileInUse(now, ini);
    if (SameName(name, inUse)) return true;
    if (!next.Load(ProfileFile(ini, name)) || next.Unread()) return false;
    CopyGeneral(now, next, nullptr);
    next.Set(kSection, L"Profile", name);
    if (!raw.empty() && !SaveProfile(ini, inUse, raw)) return false;
    if (!next.Save(ini)) { TakeBackProfile(ini, inUse, raw); return false; }
    DeleteFileW(ProfileFile(ini, name).c_str());   // (if it stays, held by another program, it is listed as one more profile)
    return true;
}

bool NewProfile(const std::wstring& ini, const std::wstring& name) {
    IniDoc now;
    std::vector<char> raw;
    now.Load(ini, &raw);
    if (now.Unread() || !ValidProfileName(name)) return false;
    const std::wstring inUse = ProfileInUse(now, ini);
    for (auto& n : ListProfiles(ini, inUse)) if (SameName(n, name)) return false;
    if (!raw.empty() && !SaveProfile(ini, inUse, raw)) return false;
    now.Set(kSection, L"Profile", name);
    if (now.Save(ini)) return true;
    TakeBackProfile(ini, inUse, raw);
    return false;
}

bool RenameProfile(const std::wstring& ini, const std::wstring& name) {
    IniDoc now;
    now.Load(ini);
    if (now.Unread() || !ValidProfileName(name)) return false;
    const std::wstring inUse = ProfileInUse(now, ini);
    if (name == inUse) return true;
    if (!SameName(name, inUse))   // (else only its capitals change)
        for (auto& n : ListProfiles(ini, inUse)) if (SameName(n, name)) return false;
    now.Set(kSection, L"Profile", name);   // (the one in use has no file in the folder)
    return now.Save(ini);
}

bool DeleteProfileInUse(HWND owner, const std::wstring& ini) {
    IniDoc now;
    now.Load(ini);
    if (now.Unread()) return false;
    const std::wstring inUse = ProfileInUse(now, ini);
    const auto names = ListProfiles(ini, inUse);
    const size_t at = std::find(names.begin(), names.end(), inUse) - names.begin();
    if (names.size() < 2 || !SwitchProfile(ini, names[at + 1 < names.size() ? at + 1 : at - 1])) return false;   // (which writes its file)
    std::wstring from = ProfileFile(ini, inUse);
    from.push_back(L'\0');   // a list of paths, ended by an empty one
    SHFILEOPSTRUCTW op{};
    op.hwnd = owner;
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    // Windows asks before it deletes for good, on a drive without a Recycle Bin.
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_SILENT;
    return SHFileOperationW(&op) == 0 && !op.fAnyOperationsAborted;
}

bool RestoreDefaultIni(const std::wstring& path, std::wstring& kept) {
    kept.clear();
    std::vector<char> def(2 + wcslen(kDefaultIni) * sizeof(wchar_t));   // as WriteDefaultIni: UTF-16LE with a BOM
    def[0] = '\xFF'; def[1] = '\xFE';
    memcpy(def.data() + 2, kDefaultIni, def.size() - 2);
    IniDoc now;
    std::vector<char> raw;
    now.Load(path, &raw);
    if (now.Unread()) return false;
    const std::wstring inUse = ProfileInUse(now, path);
    if (inUse != Settings().profile) {   // it keeps its name
        IniDoc d;
        d.LoadBytes(def);
        d.Set(kSection, L"Profile", inUse);
        def = d.Bytes();
    }
    if (raw == def) return true;
    if (!raw.empty()) {
        const std::wstring name = FreeProfileName(path, inUse, L"Before restore", 1);
        now.Set(kSection, L"Profile", name);   // (so that it is itself also when copied over Overlook.ini by hand)
        if (!SaveProfile(path, name, now.Bytes())) return false;
        kept = name;
    }
    return WriteFileReplace(path, def);
}

bool StrongerText(const std::wstring& ini, bool* changed) {
    static const struct { const wchar_t* key; double was; } kOld[] = {
        { L"Opacity", 80 }, { L"SecondaryOpacity", 70 }, { L"NowPlayingPausedOpacity", 50 } };
    auto update = [](const std::wstring& path, bool* wrote) {
        IniDoc doc;
        doc.Load(path);
        if (doc.Unread()) return false;
        bool any = false;
        for (auto& o : kOld) {
            std::wstring v;
            if (!doc.Get(kSection, o.key, v) || ParseNum(Trim(v), -1) != o.was) continue;
            doc.Set(kSection, o.key, DefaultText(*FindKey(o.key)));
            any = true;
        }
        if (any && !doc.Save(path)) return false;
        if (wrote) *wrote = any;
        return true;
    };
    if (changed) *changed = false;
    if (!update(ini, changed)) return false;
    std::vector<std::wstring> names;
    AddProfileFiles(ProfilesDir(ini), names);
    for (auto& n : names) update(ProfileFile(ini, n), nullptr);   // (one that is read-only or locked keeps its values)
    return true;
}

// Read through IniDoc, not GetPrivateProfileString: that one takes a file without a UTF-16 BOM as
// ANSI, so UTF-8 values come out garbled and a UTF-8 BOM hides the first section. IniDoc reads
// UTF-16, UTF-8 (with or without BOM) and ANSI, finds keys the same way and strips inline comments.
static std::wstring ReadStr(const Src& ini, const wchar_t* key, const std::wstring& def) {
    std::wstring s;
    if (!ini.doc.Get(ini.section, key, s)) s = def;
    return Trim(s);
}

double ParseNum(std::wstring s, double def) {
    if (!s.empty() && s.back() == L'%') s.pop_back();
    if (s.empty()) return def;
    wchar_t* end = nullptr;
    const double v = wcstod(s.c_str(), &end);
    // wcstod also reads "nan" and "inf", which Clamp() would let through (NaN fails both comparisons)
    return end == s.c_str() || !std::isfinite(v) ? def : v;
}

int ParseHm(const std::wstring& v) {
    int h = 0, m = 0;
    if (swscanf_s(v.c_str(), L"%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59) return -1;
    return h * 60 + m;
}

bool ParseBool(const std::wstring& s, bool def) {
    if (s.empty()) return def;
    const wchar_t c = (wchar_t)towlower(s[0]);
    if (c == L'1' || c == L't' || c == L'y') return true;
    if (c == L'0' || c == L'f' || c == L'n') return false;
    if (_wcsicmp(s.c_str(), L"on") == 0) return true;
    if (_wcsicmp(s.c_str(), L"off") == 0) return false;
    return def;
}

static double ReadNum(const Src& ini, const wchar_t* key, double def) {
    return ParseNum(ReadStr(ini, key, L""), def);
}

static bool ReadBool(const Src& ini, const wchar_t* key, bool def) {
    return ParseBool(ReadStr(ini, key, L""), def);
}

static COLORREF ReadColor(const Src& ini, const wchar_t* key, COLORREF def) {
    std::wstring s = ReadStr(ini, key, L"");
    if (!s.empty() && s[0] == L'#') s = s.substr(1);
    if (s.size() == 3) s = { s[0], s[0], s[1], s[1], s[2], s[2] };
    if (s.size() != 6) return def;
    wchar_t* end = nullptr;
    unsigned long v = wcstoul(s.c_str(), &end, 16);
    if (*end) return def;
    return RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
}

Place PlaceOf(const Settings& s) {
    auto is = [&](const wchar_t* name) { return _wcsicmp(s.position.c_str(), name) == 0; };
    Place p;
    p.centre = is(L"centre") || is(L"center");
    p.right = is(L"top-right") || is(L"bottom-right");
    p.bottom = is(L"bottom-left") || is(L"bottom-right");
    p.corner = p.right || p.bottom || is(L"top-left");
    return p;
}

bool ShadowInLayers(const Settings& s) {
    if (_wcsicmp(s.shadowStyle.c_str(), L"single") == 0) return false;
    if (_wcsicmp(s.shadowStyle.c_str(), L"layers") == 0) return true;
    const Settings d;
    return s.shadowOpacity == d.shadowOpacity && s.shadowBlur == d.shadowBlur && s.shadowOffsetY == d.shadowOffsetY;
}

std::wstring SaverPlace(const std::wstring& v) {
    for (const wchar_t* place : { L"desktop", L"top", L"top-left", L"top-right", L"bottom-left", L"bottom-right" })
        if (_wcsicmp(v.c_str(), place) == 0) return place;
    return L"centre";
}

static double Clamp(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ---------------------------------------------------------------- the key table

namespace {
constexpr bool kApp = true, kMon = false;   // app-wide, or can be set per monitor
constexpr bool kListed = true, kUnlisted = false;   // in the default ini or not
KeyDef B(const wchar_t* k, bool Settings::*m, bool app = kMon, bool listed = kListed) {
    KeyDef d{ k, KeyType::Bool, app, listed }; d.b = m; return d;
}
KeyDef N(const wchar_t* k, double Settings::*m, double lo, double hi, bool app = kMon, bool listed = kListed) {
    KeyDef d{ k, KeyType::Num, app, listed }; d.n = m; d.lo = lo; d.hi = hi; return d;
}
KeyDef S(const wchar_t* k, std::wstring Settings::*m, bool app = kMon) {
    KeyDef d{ k, KeyType::Str, app, kListed }; d.s = m; return d;
}
KeyDef C(const wchar_t* k, COLORREF Settings::*m) {
    KeyDef d{ k, KeyType::Color, kMon, kListed }; d.c = m; return d;
}
// Special keys: their reading is written out in ReadClockKeys / LoadSettingsFrom.
KeyDef X(const wchar_t* k, bool Settings::*m, const wchar_t* def, bool app) {
    KeyDef d{ k, KeyType::Special, app, kListed }; d.b = m; d.specialDef = def; return d;
}
// Every key added from now on says in which release: the settings window marks it as new after the update.
KeyDef New(const wchar_t* since, KeyDef d) { d.since = since; return d; }

using St = Settings;
const KeyDef kKeys[] = {
    // Per monitor (ReadClockKeys)
    New(L"0.6.0", S(L"Position", &St::position)),   // top | centre | top-left | top-right | bottom-left | bottom-right
    N(L"VerticalPosition", &St::verticalPos, 0, 100),
    N(L"HorizontalOffset", &St::horizontalOffset, -10000, 10000),
    N(L"TimeSize", &St::timeSize, 4, 1000),
    N(L"DateSize", &St::dateSize, 4, 400),
    N(L"Gap", &St::gap, -500, 1000),
    N(L"TimeLetterSpacing", &St::timeTracking, -50, 100),
    N(L"DateLetterSpacing", &St::dateTracking, -50, 100),
    C(L"Color", &St::color),
    C(L"DarkColor", &St::darkColor),
    N(L"Opacity", &St::opacity, 0, 100),
    B(L"AutoContrast", &St::autoContrast),
    N(L"BrightThreshold", &St::brightThreshold, 0, 100),
    N(L"Tint", &St::tint, 0, 100),
    B(L"Shadow", &St::shadow),
    N(L"ShadowOpacity", &St::shadowOpacity, 0, 100),
    N(L"ShadowBlur", &St::shadowBlur, 0, 100),
    N(L"ShadowOffsetY", &St::shadowOffsetY, -100, 100),
    New(L"0.6.0", S(L"ShadowStyle", &St::shadowStyle)),   // auto | layers | single
    B(L"AdaptiveLegibility", &St::adaptiveLegibility),
    B(L"ShowWeather", &St::showWeather),
    New(L"0.5.1", B(L"HighLow", &St::highLow)),
    B(L"FeelsLike", &St::feelsLike),
    N(L"FeelsLikeDiff", &St::feelsLikeDiff, 0, 50),
    B(L"Wind", &St::wind),
    N(L"WindThreshold", &St::windThreshold, 0, 500),
    B(L"SunTimes", &St::sunTimes),
    N(L"SunHours", &St::sunHours, 0, 24),
    [] { KeyDef d{ L"WeatherMaxWidth", KeyType::Special, kMon, kListed };   // "1.8" = 180 %, then clamped
         d.n = &St::weatherMaxWidth; d.lo = 50; d.hi = 1000; return d; }(),
    B(L"PixelShift", &St::pixelShift),
    N(L"PixelShiftRange", &St::pixelShiftRange, 1, 20),
    B(L"NightDim", &St::nightDim),
    N(L"NightOpacity", &St::nightOpacity, 0, 100),
    S(L"NightStart", &St::nightStart),
    S(L"NightEnd", &St::nightEnd),
    X(L"ScreensaverBackground", &St::screensaverWallpaper, L"black", kMon),   // black | wallpaper
    N(L"ScreensaverWallpaperDim", &St::screensaverWallpaperDim, 0, 90),
    S(L"ScreensaverDrift", &St::screensaverDrift),   // both | vertical | off
    N(L"ScreensaverDriftMinutes", &St::screensaverDriftMinutes, 1, 60),
    S(L"ScreensaverPosition", &St::screensaverPosition),   // centre | desktop | top | top-left | top-right | bottom-left | bottom-right
    B(L"Show", &St::show, kMon, kUnlisted),   // only mentioned in the default ini's comments
    B(L"UV", &St::uv),
    N(L"UVThreshold", &St::uvThreshold, 0, 20),
    B(L"AirQuality", &St::airQuality),
    B(L"NowPlaying", &St::nowPlaying),
    New(L"0.5.1", S(L"NowPlayingText", &St::nowPlayingText)),   // title-artist | artist-title | title | artist
    New(L"0.5.1", N(L"NowPlayingMaxWidth", &St::nowPlayingMaxWidth, 50, 1000)),   // without it: as WeatherMaxWidth
    N(L"NowPlayingLinger", &St::nowPlayingLinger, 0, 3600),
    N(L"NowPlayingPausedOpacity", &St::nowPlayingPausedOpacity, 0, 100),
    N(L"SecondaryOpacity", &St::secondaryOpacity, 0, 100),
    N(L"WeatherSize", &St::weatherSize, 4, 400),
    N(L"WeatherGap", &St::weatherGap, -500, 1000),
    N(L"RainThreshold", &St::rainThreshold, 0, 100),
    B(L"WeatherEffects", &St::weatherEffects),
    N(L"WeatherEffectsOpacity", &St::weatherEffectsOpacity, 0, 100),
    B(L"WeatherEffectsLightning", &St::weatherEffectsLightning),
    New(L"0.6.0", N(L"WeatherEffectsLightningEvery", &St::weatherEffectsLightningEvery, 6, 60)),
    New(L"0.6.0", B(L"WeatherEffectsSun", &St::weatherEffectsSun)),
    New(L"0.6.0", S(L"WeatherEffectsStyle", &St::weatherEffectsStyle)),   // smooth | paper
    S(L"WeatherEffectsForce", &St::weatherEffectsForce),
    N(L"TransitionMs", &St::transitionMs, 0, 5000),
    New(L"0.6.0", S(L"TransitionStyle", &St::transitionStyle)),   // roll | fade
    B(L"Hour24", &St::hour24),
    B(L"LeadingZero", &St::leadingZero),
    B(L"ShowAmPm", &St::showAmPm),
    S(L"DateFormat", &St::dateFormat),
    S(L"DateLocale", &St::dateLocale),
    S(L"TimeFeatures", &St::timeFeatures),
    S(L"DateFeatures", &St::dateFeatures),

    // App-wide: [Clock] only (LoadSettingsFrom)
    S(L"Monitor", &St::monitor, kApp),
    S(L"WeatherCity", &St::weatherCity, kApp),   // then one pair of "quotes" is dropped
    X(L"WeatherUnits", &St::weatherFahrenheit, L"C", kApp),   // C | F
    N(L"RainHours", &St::rainHours, 1, 48, kApp),
    B(L"StartWithWindows", &St::startWithWindows, kApp),
    B(L"TrayIcon", &St::trayIcon, kApp),
    B(L"CheckForUpdates", &St::checkForUpdates, kApp),
    X(L"UpdateChannel", &St::updateBeta, L"stable", kApp),   // stable | beta
    B(L"HideClocks", &St::hideClocks, kApp),
    S(L"HiddenMonitors", &St::hiddenMonitors, kApp),
    New(L"0.6.0", S(L"Profile", &St::profile, kApp)),   // then ProfileInUse: a name that can't be one is "Default"
    S(L"NowPlayingApps", &St::nowPlayingApps, kApp),
    B(L"Log", &St::log, kApp),
    B(L"LogPrivate", &St::logPrivate, kApp),
    B(L"WeatherEffectsOnBattery", &St::weatherEffectsOnBattery, kApp),
    B(L"WeatherEffectsOverRemote", &St::weatherEffectsOverRemote, kApp),
    B(L"ScreensaverHiddenMonitors", &St::screensaverHiddenMonitors, kApp),

    // The debug menu (app-wide, not in the default file: it is hidden). Only used while DebugMode=1.
    B(L"DebugMode", &St::debugMode, kApp, kUnlisted),
    B(L"DebugEffectsEverywhere", &St::debugEffectsEverywhere, kApp, kUnlisted),
    [] { KeyDef d{ L"DebugWeatherCode", KeyType::Special, kApp, kUnlisted };   // 0-99, "" = -1
         d.i = &St::debugWeatherCode; return d; }(),
    B(L"DebugWindOn", &St::debugWindOn, kApp, kUnlisted),
    N(L"DebugWind", &St::debugWind, -60, 60, kApp, kUnlisted),
    B(L"DebugDensityOn", &St::debugDensityOn, kApp, kUnlisted),
    N(L"DebugDensity", &St::debugDensity, 25, 200, kApp, kUnlisted),
    B(L"DebugNight", &St::debugNight, kApp, kUnlisted),
    B(L"DebugIgnorePauses", &St::debugIgnorePauses, kApp, kUnlisted),
    B(L"DebugWeatherLine", &St::debugWeatherLine, kApp, kUnlisted),
    [] { KeyDef d{ L"DebugMoonPhase", KeyType::Special, kApp, kUnlisted };   // 0-7, "" = -1
         d.i = &St::debugMoonPhase; return d; }(),
    B(L"DebugTimeOn", &St::debugTimeOn, kApp, kUnlisted),
    [] { KeyDef d = S(L"DebugTime", &St::debugTime, kApp); d.inDefaultIni = kUnlisted; return d; }(),   // HH:MM
};
}   // namespace

const KeyDef* SettingKeys(size_t* count) {
    *count = ARRAYSIZE(kKeys);
    return kKeys;
}

const KeyDef* FindKey(const std::wstring& name) {
    for (const KeyDef& k : kKeys) if (_wcsicmp(k.name, name.c_str()) == 0) return &k;
    return nullptr;
}

std::wstring DefaultText(const KeyDef& k) {
    static const Settings d;
    if (k.specialDef) return k.specialDef;
    if (k.b) return d.*k.b ? L"1" : L"0";
    if (k.s) return d.*k.s;
    if (k.i) return d.*k.i < 0 ? std::wstring() : std::to_wstring(d.*k.i);
    wchar_t buf[64];
    if (k.c) {
        swprintf_s(buf, L"#%02X%02X%02X", GetRValue(d.*k.c), GetGValue(d.*k.c), GetBValue(d.*k.c));
        return buf;
    }
    swprintf_s(buf, L"%.6f", d.*k.n);   // 16.5, 145, -2: no trailing zeros
    std::wstring t = buf;
    while (t.back() == L'0') t.pop_back();
    if (t.back() == L'.') t.pop_back();
    return t == L"-0" ? L"0" : t;
}

// One plain row; Special rows are read by their own code.
static void ReadRow(const Src& ini, const KeyDef& k, const Settings& d, Settings& s) {
    switch (k.type) {
    case KeyType::Bool:  s.*k.b = ReadBool(ini, k.name, d.*k.b); break;
    case KeyType::Num:   s.*k.n = Clamp(ReadNum(ini, k.name, d.*k.n), k.lo, k.hi); break;
    case KeyType::Str:   s.*k.s = ReadStr(ini, k.name, d.*k.s); break;
    case KeyType::Color: s.*k.c = ReadColor(ini, k.name, d.*k.c); break;
    case KeyType::Special: break;
    }
}

// Keys that can also be set per monitor; defaults (and missing keys) come from `d`.
static void ReadClockKeys(const Src& ini, const Settings& d, Settings& s) {
    for (const KeyDef& k : kKeys) if (!k.appWide) ReadRow(ini, k, d, s);
    s.weatherMaxWidth  = ReadNum(ini, L"WeatherMaxWidth", d.weatherMaxWidth);
    if (s.weatherMaxWidth > 0 && s.weatherMaxWidth <= 5) s.weatherMaxWidth *= 100;   // "1.8" = 1.8x the time = 180%
    s.weatherMaxWidth  = Clamp(s.weatherMaxWidth, 50, 1000);
    // Up to 0.5.0 WeatherMaxWidth was both lines' width: it still is where NowPlayingMaxWidth isn't set.
    if (std::wstring own; !ini.doc.Get(ini.section, L"NowPlayingMaxWidth", own) && d.nowPlayingMaxWidth == d.weatherMaxWidth)
        s.nowPlayingMaxWidth = s.weatherMaxWidth;
    s.screensaverWallpaper = _wcsicmp(ReadStr(ini, L"ScreensaverBackground", d.screensaverWallpaper ? L"wallpaper" : L"black").c_str(), L"wallpaper") == 0;
}

// Takes over what the app left under its old name (DesktopClock) in its own folder: the settings
// and weather cache are renamed once, and an old Start with Windows entry for this folder is
// removed (ApplySettings re-creates it under the new name when StartWithWindows=1). Another
// program's "DesktopClock" entry, pointing elsewhere, is left alone.
static void MigrateOldName() {
    const std::wstring dir = ExeDir() + L"\\";
    auto take = [&](const std::wstring& oldName, const std::wstring& now) {
        const std::wstring old = dir + oldName;
        if (_wcsicmp(old.c_str(), now.c_str()) != 0 && GetFileAttributesW(now.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES && MoveFileW(old.c_str(), now.c_str()))
            Log(L"settings: took over %s", oldName.c_str());
    };
    take(std::wstring(kOldName) + L".ini", IniPath());
    take(std::wstring(kOldName) + L".weather.ini", ExeBase() + L".weather.ini");
    wchar_t buf[MAX_PATH * 2]; DWORD cb = sizeof(buf);
    if (_wcsicmp(kOldName, kRunName) != 0 &&
        RegGetValueW(HKEY_CURRENT_USER, kRunKey, kOldName, RRF_RT_REG_SZ, nullptr, buf, &cb) == ERROR_SUCCESS) {
        const std::wstring cmd = buf, mine = L"\"" + dir;
        if (_wcsnicmp(cmd.c_str(), mine.c_str(), mine.size()) == 0) {
            HKEY k;
            if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) == ERROR_SUCCESS) {
                RegDeleteValueW(k, kOldName);
                RegCloseKey(k);
            }
        }
    }
}

Settings LoadSettings(bool* unread) {
    MigrateOldName();
    const std::wstring path = IniPath();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        WriteDefaultIni(path);
        NewSettingsFirstInstall();
    }
    return LoadSettingsFrom(path, unread);
}

Settings LoadSettingsAtStart(bool* unread) {
    bool locked = false;
    Settings s = LoadSettings(&locked);
    for (int i = 0; locked && i < 10; ++i) {   // by a sync or a backup at logon, say
        Sleep(100);
        s = LoadSettings(&locked);
    }
    if (unread) *unread = locked;
    return s;
}

Settings LoadSettingsFrom(const std::wstring& path, bool* unread) {
    IniDoc doc;
    doc.Load(path);   // a missing or unreadable file reads as empty: every key at its default
    if (unread) *unread = doc.Unread();
    const Src ini{ doc, kSection };

    Settings d, s;
    ReadClockKeys(ini, d, s);
    // App-wide keys: [Clock] only.
    for (const KeyDef& k : kKeys) if (k.appWide) ReadRow(ini, k, d, s);
    if (s.weatherCity.size() >= 2 && s.weatherCity.front() == L'"' && s.weatherCity.back() == L'"')
        s.weatherCity = s.weatherCity.substr(1, s.weatherCity.size() - 2);
    {
        std::wstring u = ReadStr(ini, L"WeatherUnits", L"C");
        s.weatherFahrenheit = !u.empty() && towupper(u[0]) == L'F';
    }
    s.updateBeta       = _wcsicmp(ReadStr(ini, L"UpdateChannel", L"stable").c_str(), L"beta") == 0;
    auto whole = [&](const wchar_t* key, long hi) {   // 0 to hi, else -1
        const std::wstring t = ReadStr(ini, key, L"");
        wchar_t* end = nullptr;
        const long v = t.empty() ? -1 : wcstol(t.c_str(), &end, 10);
        return !t.empty() && end != t.c_str() && v >= 0 && v <= hi ? (int)v : -1;
    };
    s.debugWeatherCode = whole(L"DebugWeatherCode", 99);
    s.debugMoonPhase = whole(L"DebugMoonPhase", 7);
    if (s.debugMode && s.debugEffectsEverywhere) s.weatherEffects = true;   // so the pause watch follows too
    return s;
}

std::vector<std::wstring> MonitorSections() {
    IniDoc doc;
    doc.Load(IniPath());
    return MonitorSections(doc);
}

std::vector<std::wstring> MonitorSections(const IniDoc& doc) {
    std::vector<std::wstring> out;
    const size_t prefix = wcslen(kMonitorPrefix);
    for (const std::wstring& p : doc.Sections())
        if (p.size() > prefix && _wcsnicmp(p.c_str(), kMonitorPrefix, prefix) == 0) out.push_back(p.substr(prefix));
    return out;
}

Settings MonitorSettings(const Settings& base, const std::wstring& spec) {
    return MonitorSettingsFrom(IniPath(), base, spec);
}

Settings MonitorSettingsFrom(const std::wstring& path, const Settings& base, const std::wstring& spec) {
    IniDoc doc;
    doc.Load(path);
    return MonitorSettingsFrom(doc, base, spec);
}

Settings MonitorSettingsFrom(const IniDoc& doc, const Settings& base, const std::wstring& spec) {
    Settings s = base;
    ReadClockKeys(Src{ doc, kMonitorPrefix + spec }, base, s);
    if (s.debugMode && s.debugEffectsEverywhere) s.weatherEffects = true;   // also over WeatherEffects=0 here
    return s;
}

// Through IniDoc like the settings window, not WritePrivateProfileString: that one writes ANSI into a
// UTF-8 file and, with a UTF-8 BOM, adds a second [Clock] that the reader (first section) ignores.
bool SaveStringTo(const std::wstring& path, const wchar_t* key, const std::wstring& v) {
    IniDoc doc;
    doc.Load(path);   // missing: a new UTF-16LE file, as WriteDefaultIni makes
    doc.Set(kSection, key, v);
    return doc.Save(path);
}

void SaveBool(const wchar_t* key, bool v) { SaveString(key, v ? L"1" : L"0"); }

void SaveString(const wchar_t* key, const std::wstring& v) {
    if (!SaveStringTo(IniPath(), key, v)) MessageBeep(MB_ICONWARNING);   // as the settings window does
}

bool ClearForcedEffects(const std::wstring& path) {
    IniDoc doc;
    if (!doc.Load(path)) return false;
    for (const std::wstring& spec : MonitorSections(doc))
        while (doc.Remove(kMonitorPrefix + spec, L"WeatherEffectsForce")) {}
    doc.Set(kSection, L"WeatherEffectsForce", L"");
    // With a comment after it, an emptied value would read as that comment: the line goes, which means the same.
    if (std::wstring v; doc.Get(kSection, L"WeatherEffectsForce", v) && !v.empty()) doc.Remove(kSection, L"WeatherEffectsForce");
    return doc.Save(path);
}

static std::wstring RunCommand() { return L"\"" + ExePath() + L"\""; }

bool IsAutostartEnabled() {
    wchar_t buf[MAX_PATH * 2]; DWORD cb = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunName, RRF_RT_REG_SZ, nullptr, buf, &cb) != ERROR_SUCCESS) return false;
    return _wcsicmp(buf, RunCommand().c_str()) == 0;
}

void SetAutostart(bool on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &k, nullptr) != ERROR_SUCCESS) return;
    if (on) {
        std::wstring cmd = RunCommand();
        RegSetValueExW(k, kRunName, 0, REG_SZ, (const BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, kRunName);
    }
    RegCloseKey(k);
}
