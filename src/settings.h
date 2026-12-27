#pragma once
#include <windows.h>
#include <string>
#include <vector>

class IniDoc;

// All sizes are in DIPs (1 DIP = 1/96 inch; scaled by the target monitor's DPI).
struct Settings {
    // Placement
    std::wstring monitor = L"all";   // all, or a comma list of: primary | top | bottom | left | right | <index> | \\.\DISPLAYn | <name substring>
    std::wstring position = L"top";  // top | centre | top-left | top-right | bottom-left | bottom-right (PlaceOf); anything else = top
    double verticalPos   = 16.5;     // % of monitor height where the centre of the date+time block sits (position top)
    double horizontalOffset = 0.0;   // DIPs, + moves right

    // Sizes
    double timeSize      = 145.0;    // DIPs (font em size)
    double dateSize      = 32.0;     // DIPs
    double gap           = 25.0;     // DIPs between date baseline and top of the time digits
    double timeTracking  = -2.0;     // letter spacing, % of em (negative = tighter)
    double dateTracking  = 0.0;

    // Colour
    COLORREF color       = RGB(0xFF, 0xFF, 0xFF);
    COLORREF darkColor   = RGB(0x1A, 0x1A, 0x1A);
    double opacity       = 90.0;     // %
    bool   autoContrast  = true;
    double brightThreshold = 60.0;   // mean perceived lightness (L*, 0-100) above which darkColor is used
    double tint          = 35.0;     // % pull toward the wallpaper's hue behind the clock (0 = neutral)

    // Shadow
    bool   shadow        = true;
    double shadowOpacity = 30.0;     // %
    double shadowBlur    = 6.0;      // DIPs (gaussian std deviation)
    double shadowOffsetY = 1.0;      // DIPs
    std::wstring shadowStyle = L"auto";   // auto | layers | single (ShadowInLayers)
    bool   adaptiveLegibility = true;   // stronger shadow where the wallpaper needs it

    // Weather line under the time (Open-Meteo); off while weatherCity is empty
    std::wstring weatherCity;        // "Lisbon", "Porto, PT", a postcode...
    bool   weatherFahrenheit = false;
    bool   showWeather   = true;     // per-monitor switch for the line
    bool   highLow       = true;     // today's high and low after the temperature
    bool   feelsLike     = true;     // "feels 12°" when it differs from the temperature by >= feelsLikeDiff
    double feelsLikeDiff = 2.0;
    bool   wind          = true;     // wind speed/direction when >= windThreshold (km/h, or mph with F)
    double windThreshold = 20.0;
    bool   sunTimes      = true;     // next sunrise/sunset when it is within sunHours (0 = always)
    double sunHours      = 3.0;
    double weatherMaxWidth = 150.0;  // % of the time's width the line may take; extras give way beyond it
    bool   uv            = true;     // "UV 7" from UVThreshold
    double uvThreshold   = 6.0;
    bool   airQuality    = true;     // "Air poor" and worse (European index; US index with Fahrenheit)

    // Now-playing line under the weather (Windows' media controls: Spotify, browsers...)
    bool   nowPlaying    = true;
    // App-wide: the media apps the line listens to (see MediaSetApps); "all" = every app
    std::wstring nowPlayingApps = L"Spotify, Apple Music, iTunes, TIDAL, Deezer, Amazon Music, Qobuz, YouTube Music, "
                                  L"Pandora, foobar2000, MusicBee, AIMP, Winamp, Plexamp, Cider";
    std::wstring nowPlayingText = L"title-artist";   // title-artist | artist-title | title | artist
    double nowPlayingMaxWidth = 150.0;   // % of the time's width before the line is cut; unset in the ini: as WeatherMaxWidth
    double nowPlayingLinger = 60.0;  // seconds the line stays after playback pauses
    double nowPlayingPausedOpacity = 60.0;   // % of the text's opacity while paused
    double secondaryOpacity = 80.0;   // weather and now-playing lines, % of opacity
    double weatherSize   = 28.0;     // DIPs
    double weatherGap    = 35.0;     // DIPs between the time baseline and the top of the weather line's capitals
    double rainThreshold = 30.0;     // show the chance of rain when it reaches this % ...
    double rainHours     = 6.0;      // ... within this many hours

    // Weather effects: abstract shapes over the wallpaper, below the clock and icons (per monitor)
    bool   weatherEffects = false;
    double weatherEffectsOpacity = 40.0;   // % the most opaque shape gets
    bool   weatherEffectsLightning = true; // soft glows in thunderstorms
    double weatherEffectsLightningEvery = 13;   // seconds between them, on average (never under 6 apart)
    bool   weatherEffectsSun = true;       // a sun on clear days, a moon and stars on clear nights
    std::wstring weatherEffectsStyle = L"smooth";   // smooth | paper; anything else = smooth
    std::wstring weatherEffectsForce;      // "" = from the weather; sun | moon | clouds-light | clouds | clouds-heavy | fog | rain-light | rain | rain-heavy | sleet | thunder | hail | snow-light | snow | snow-heavy = always that
    bool   weatherEffectsOnBattery = false;   // app-wide: keep them running on battery (PCs without one never pause)
    bool   weatherEffectsOverRemote = false;  // app-wide: keep them running in a Remote Desktop session

    // Debug menu (app-wide, hidden: Ctrl+Shift+D in the settings window). Every Debug* key is
    // ignored unless debugMode is on, so a normal install is never affected by leftovers.
    bool   debugMode     = false;
    bool   debugEffectsEverywhere = false;   // WeatherEffects treated as on for every clock (applied by LoadSettings/MonitorSettings)
    int    debugWeatherCode = -1;            // a WMO code replacing the reading's (counts as fresh, even without a city); -1 = real weather
    bool   debugWindOn   = false;
    double debugWind     = 0.0;              // km/h, + = blowing toward the right of the screen
    bool   debugDensityOn = false;
    double debugDensity  = 100.0;            // % of the effect's amount
    bool   debugNight    = false;            // effects drawn as at night
    bool   debugIgnorePauses = false;        // effects run when covered, on battery... (not with the display off or locked)
    bool   debugTimeOn   = false;            // the desktop clocks stand still at debugTime (the screensaver keeps the real time)
    bool   debugWeatherLine = false;         // the desktop clocks' weather line shows a made-up reading with every extra (MadeUpReading)
    int    debugMoonPhase = -1;              // 0 new .. 4 full .. 7, for the effects and the weather line; -1 = the real one
    std::wstring debugTime = L"10:00";       // HH:MM, 24-hour, today; not a time = the real one

    // OLED care (per monitor)
    bool   pixelShift    = false;    // move the clock along a slow loop, 1 px at a time
    double pixelShiftRange = 4.0;    // physical pixels each way
    bool   nightDim      = false;    // lower the opacity between sunset and sunrise
    double nightOpacity  = 45.0;     // %
    std::wstring nightStart = L"20:00";   // used when there are no sunset/sunrise times (weather off)
    std::wstring nightEnd   = L"07:00";

    // Screensaver (Overlook.scr)
    bool   screensaverWallpaper = false;   // ScreensaverBackground=wallpaper: the monitor's wallpaper, darkened, instead of black
    double screensaverWallpaperDim = 50.0; // % the wallpaper is darkened (only with the wallpaper background)
    std::wstring screensaverDrift = L"both";       // both (up, down and across) | vertical | off (still, centred)
    double screensaverDriftMinutes = 5.0;          // minutes between drift steps
    std::wstring screensaverPosition = L"centre";  // desktop (where the desktop clock sits), or a place of its own: centre, or Position's others (SaverPlace)
    bool   screensaverHiddenMonitors = true;       // app-wide: a monitor whose desktop clock is hidden still shows it in the screensaver

    // Crossfade when the displayed text changes (0 = instant)
    double transitionMs  = 500.0;
    std::wstring transitionStyle = L"roll";   // how changed digits change: roll | fade; anything else = roll

    // Formats
    bool   hour24        = true;
    bool   leadingZero   = true;     // "07:05" vs "7:05"
    bool   showAmPm      = false;    // only in 12h mode
    std::wstring dateFormat = L"dddd, MMMM d";  // Windows date picture (GetDateFormatEx)
    std::wstring dateLocale = L"en-US";
    std::wstring timeFeatures;       // more OpenType features for the time, e.g. "ss01" (its equal-width digits are always on)
    std::wstring dateFeatures;

    // App
    bool   startWithWindows = false;
    bool   trayIcon      = true;
    bool   checkForUpdates = true;   // app-wide: once a day, ask GitHub for the latest release
    bool   updateBeta    = false;    // UpdateChannel=beta: pre-releases count too
    bool   show          = true;     // per monitor: this monitor shows a clock (tray menu checkboxes)
    bool   hideClocks    = false;    // app-wide: hide every clock (tray menu)
    std::wstring hiddenMonitors;     // app-wide: "Monitor name;\\.\DISPLAY3" - clocks switched off in the tray menu
    std::wstring profile = L"Default";   // app-wide: the name of the profile in use (ProfileInUse checks it)
    bool   log           = false;
    bool   logPrivate    = false;    // app-wide: wallpaper names, track titles and the weather place unmasked in the log
};

// Position, read. Top and Centre: the lines centred under one another. A corner: a smaller time against the
// screen's side with the weather beside it, the date and what is playing under it (CornerSizes in render.cpp).
struct Place {
    bool corner = false, right = false, bottom = false;   // right, bottom: which corner
    bool centre = false;                                  // the middle of the screen, else as VerticalPosition says
    bool operator==(const Place&) const = default;
};
Place PlaceOf(const Settings& s);
// Whether the shadow is drawn in two layers sized to each line (ShadowOf in render.h) or as one blur for all lines.
// ShadowStyle=auto, the default: in layers, unless ShadowOpacity, ShadowBlur or ShadowOffsetY was changed; what someone
// tuned keeps the look it was tuned for.
bool ShadowInLayers(const Settings& s);
std::wstring SaverPlace(const std::wstring& v);   // ScreensaverPosition as the screensaver reads it: one of its values, centre for anything else

// One row per Overlook.ini key: its name, where it may be set, the Settings field it fills and,
// for numbers, the range it is clamped to. Defaults live only in Settings{} above. The reader loops
// over this table; the settings window takes its defaults and app-wide flags from it; --ini-test
// checks the table, the reader and the default ini against each other.
enum class KeyType {
    Bool, Num, Str, Color,
    Special,   // read by its own code in settings.cpp (WeatherMaxWidth, WeatherUnits, ...)
};
struct KeyDef {
    const wchar_t* name;
    KeyType type;
    bool appWide;                           // read from [Clock] only; otherwise [Monitor <which>] can override it
    bool inDefaultIni;                      // written by WriteDefaultIni (Show and the Debug* keys are not)
    bool   Settings::*b = nullptr;          // the field: exactly one of these is set
    double Settings::*n = nullptr;
    std::wstring Settings::*s = nullptr;
    COLORREF Settings::*c = nullptr;
    int    Settings::*i = nullptr;
    double lo = 0, hi = 0;                  // Num (and WeatherMaxWidth): the clamp
    const wchar_t* specialDef = nullptr;    // Special with a bool field: the default as ini text ("C", "black"...)
    const wchar_t* since = nullptr;         // the release it arrived in ("0.6.0", without -beta); none: before 0.5.1 (newsettings.h)
};
const KeyDef* SettingKeys(size_t* count);
const KeyDef* FindKey(const std::wstring& name);   // case-insensitive; nullptr if unknown
std::wstring DefaultText(const KeyDef& k);         // Settings{}'s value as ini text ("1", "16.5", "#FFFFFF", "C")
// An ini value (already trimmed) as the clock reads it; `def` when empty or not understood.
bool ParseBool(const std::wstring& s, bool def);   // 1/true/yes/on, 0/false/no/off (by first letter)
double ParseNum(std::wstring s, double def);       // a number, an optional trailing %; no nan or inf
int ParseHm(const std::wstring& v);                // "HH:MM" -> minutes after midnight, or -1

std::wstring DataDir();   // where Overlook.ini, .log and .weather.ini live: the exe's folder, or %APPDATA%\Overlook if it can't be written
bool SettingsMovedToAppData();   // DataDir() isn't the exe's folder: an Overlook.ini beside the exe is ignored after the first copy
std::wstring ExeBase();   // DataDir() + the exe's name without ".exe"
std::wstring IniPath();
std::wstring ExeDir();
std::wstring ExePath();
// Overlook.scr (the screensaver) is a copy of the exe in the settings folder (DataDir).
enum class SaverSync { Current, Copied, Failed };
// Copies the exe over Overlook.scr when it differs (size or last-write time); with create, also when
// it is missing. Failed: *error is the Win32 error (the file in use, the folder not writable).
SaverSync SyncSaverCopy(bool create, DWORD* error);
SaverSync SyncSaverCopy(const std::wstring& exe, const std::wstring& scr, bool create, DWORD* error);   // any two paths (--ini-test)
std::wstring SaverPath();
void WriteDefaultIni(const std::wstring& path);
// The file back to what WriteDefaultIni writes, under the name of the profile in use. What was there is kept as a new
// profile first, and kept gets its name ("" when there was nothing to change or to keep). false: the profile or the
// file couldn't be written, and Overlook.ini is as it was.
bool RestoreDefaultIni(const std::wstring& path, std::wstring& kept);
// 0.6.0's stronger text for a file from before it: every version since 0.2.0 wrote the old defaults (Opacity 80,
// SecondaryOpacity 70, NowPlayingPausedOpacity 50) out, so new ones alone would only reach first installs. In [Clock] of
// <ini> and of each profile, a key still at its old default gets the new one; any other value, and the [Monitor ...]
// sections, stay. Only once per install (NewDefaultsStart): after that an 80 is someone's choice.
// false: <ini> couldn't be read or written. *changed: <ini> was.
bool StrongerText(const std::wstring& ini, bool* changed);

// Profiles: <ini> is the one in use, named by its Profile= key; the others are files in "<ini's name> profiles".
// What the General page sets (and Debug*) stays the same when switching. All of these return false when a file
// couldn't be read or written, or the name can't be used; <ini> is then as it was.
constexpr size_t kProfileNameMax = 40;
bool ValidProfileName(const std::wstring& name);        // can be a file name and an ini value
std::wstring ProfileInUse(const IniDoc& doc, const std::wstring& ini);   // doc: <ini> as it is now
bool ProfileHasFile(const std::wstring& ini, const std::wstring& name);
std::vector<std::wstring> ListProfiles(const std::wstring& ini, const std::wstring& inUse);   // sorted, with the one in use
std::wstring FreeProfileName(const std::wstring& ini, const std::wstring& inUse, const std::wstring& base, int first);   // "base", "base 2"...
bool SwitchProfile(const std::wstring& ini, const std::wstring& name);
void CopyGeneral(const IniDoc& from, IniDoc& to, const IniDoc* since);   // the keys that stay when switching; since: only those that changed from it
bool NewProfile(const std::wstring& ini, const std::wstring& name);      // a copy of the one in use, which it then is
bool RenameProfile(const std::wstring& ini, const std::wstring& name);   // the one in use
bool DeleteProfileInUse(HWND owner, const std::wstring& ini);            // to the Recycle Bin, after switching to its neighbour

// [Clock]. *unread: the file is there but couldn't be read (another program has it locked), so these are the defaults.
Settings LoadSettings(bool* unread = nullptr);
Settings LoadSettingsAtStart(bool* unread = nullptr);   // the same, giving a locked file up to a second: before there is a window to hold up
Settings LoadSettingsFrom(const std::wstring& path, bool* unread = nullptr);   // the same from any file (LoadSettings minus migration and the default file)
// Spec part of each [Monitor <spec>] section, in file order.
std::vector<std::wstring> MonitorSections();
// base with the keys of [Monitor <spec>] applied (app-wide keys stay as in base).
Settings MonitorSettings(const Settings& base, const std::wstring& spec);
Settings MonitorSettingsFrom(const std::wstring& path, const Settings& base, const std::wstring& spec);   // the same from any file
// The same two from a file already loaded (one read for many monitors).
std::vector<std::wstring> MonitorSections(const IniDoc& doc);
Settings MonitorSettingsFrom(const IniDoc& doc, const Settings& base, const std::wstring& spec);
void SaveBool(const wchar_t* key, bool v);
void SaveString(const wchar_t* key, const std::wstring& v);   // into [Clock]
bool SaveStringTo(const std::wstring& path, const wchar_t* key, const std::wstring& v);   // the same into any file, keeping its encoding

// Back to the real weather everywhere: WeatherEffectsForce emptied in [Clock] and taken out of every [Monitor ...] section.
bool ClearForcedEffects(const std::wstring& path);

// HKCU Run key
bool IsAutostartEnabled();
void SetAutostart(bool on);

void Log(const wchar_t* fmt, ...);
extern bool g_logEnabled;
extern bool g_logPrivate;   // LogPrivate: Private() and friends pass text through unmasked

// For the log: s itself with LogPrivate=1, otherwise "<private 3>": the same name keeps its number until the
// app ends, so it can still be followed through a log without being readable.
std::wstring Private(const std::wstring& s);
// A file path the same way, keeping the extension: "<wallpaper 4 .jpg>".
std::wstring PrivatePath(const std::wstring& path, const wchar_t* what);
// text with every occurrence of secret masked (e.g. the city inside an error message).
std::wstring PrivateIn(const std::wstring& text, const std::wstring& secret);
