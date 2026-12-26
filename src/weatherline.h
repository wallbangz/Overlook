#pragma once
#include <windows.h>
#include <string>
#include "settings.h"
#include "weather.h"

// Building the weather line under the time from a reading. Pure functions (no globals), so the
// live clock and the --weather-test gallery produce exactly the same text.

// Hide the line once the reading is this old.
constexpr ULONGLONG kWeatherStaleSeconds = 3 * 60 * 60;

// "<cloud> 12°  feels 9°  ↑15° ↓7°  <wind> 32 km/h NW  <umbrella> 60% at 15:00  <sunset> 17:21"
// (icons are icons.h / render.h placeholders), or "" when the line
// is off for this monitor, the reading is invalid, stale (older than kWeatherStaleSeconds at
// nowUtc), or in other units than `fahrenheit` asks for. Each extra appears only when it
// matters (FeelsLike/FeelsLikeDiff, Wind/WindThreshold, RainThreshold/RainHours,
// SunTimes/SunHours in `s`). Times are shown in the PC's local time zone, in the clock's
// 12/24-hour format. Sunrise/sunset icons are the kSunriseIcon / kSunsetIcon placeholders
// from render.h. nowUtc: FILETIME ticks, UTC.
// omit: extras to leave out (WeatherExtra flags); shown (optional): the extras the line has.
// In a corner (Position) it is two lines, with a line break between them: the second is the high and low (HighLow=0: only the first),
// each arrow with kIconGap after it, so that the renderer can line both up in columns.
enum WeatherExtra : unsigned { kExtraFeels = 1, kExtraWind = 2, kExtraRain = 4, kExtraSun = 8, kExtraAir = 16, kExtraUv = 32 };
std::wstring FormatWeatherLine(const WeatherReading& w, ULONGLONG nowUtc, const Settings& s, bool fahrenheit,
                               unsigned omit = 0, unsigned* shown = nullptr);

// The debug menu's Full weather line: a cold, windy, wet reading at nowUtc that has every extra, however high its
// threshold is in `s`. code: the WMO code of its icon.
WeatherReading MadeUpReading(ULONGLONG nowUtc, const Settings& s, bool fahrenheit, int code, bool day);

// Between an icon and the text it belongs to: clearly less than between two groups, so it isn't read with the
// one before it.
constexpr wchar_t kIconGap = L'\u2004';   // a third of an em
// Between two groups: en + a third (~0.8 em; a full em left holes).
constexpr wchar_t kGroupGap[] = L"\u2002\u2004";

// Prepare() a frame (see render.h) whose weather line is no wider than WeatherMaxWidth % of the time, nor
// than the screen (room): on a busy day extras are left out, least important first (sunrise/sunset, wind,
// UV, air, feels-like, rain), until it fits. The reference is "00:00" whatever the time, so the result
// doesn't change with the digits, the hour or AM/PM. w may be null (no line). line/dropped (optional): the text used
// (without a line break) and the extras left out. room: see ClockRenderer::Prepare.
class ClockRenderer;
struct FrameLayout;
bool PrepareFitted(ClockRenderer& r, const Settings& s, UINT dpi, const std::wstring& date, const std::wstring& time,
                   const WeatherReading* w, ULONGLONG nowUtc, bool fahrenheit, FrameLayout& f,
                   std::wstring* line = nullptr, unsigned* dropped = nullptr, const std::wstring& media = std::wstring(),
                   float room = 0);

// A track title without the extras that crowd the now-playing line: bracketed "(feat. ...)",
// "(with ...)", "[From ...]", "(prod. ...)", remaster notes, and a " - 2011 Remaster" suffix.
// Version info that changes the music ("(Live)", "(Remix)", "(Acoustic)") stays.
std::wstring CleanTrackTitle(const std::wstring& title);
// The now-playing line's text as NowPlayingText asks: "Title — Artist" (title-artist, and anything not
// understood), "Artist — Title" (artist-title), or one alone (title, artist). No artist: always the title.
std::wstring TrackLine(const std::wstring& title, const std::wstring& artist, const std::wstring& show);

// A title or an artist as the player gives it (a web page can set any text), fit for one line: line breaks and
// other control characters become spaces, the renderer's own icon placeholders go, and a very long one is cut.
std::wstring TrackText(const std::wstring& raw);

// Moon phase 0..7 (0 new, 4 full) at nowUtc, as seen from the given hemisphere.
int MoonPhaseIndex(ULONGLONG nowUtc, bool southern);
int MoonSeen(int phase, bool southern);   // a phase as seen from there: the south has the other side lit
// The same, not in steps: 0 new, 0.5 full, up to 1. Worked out from the date alone, 18 hours off at most.
double MoonPhase(ULONGLONG nowUtc, bool southern);

// Whether it is night at nowUtc according to the reading's sunrise/sunset times (the next sun
// event is a sunrise). Returns false when the reading has no usable sun times.
bool SunNight(const WeatherReading& w, ULONGLONG nowUtc, bool& night);
// Whether it is day there at nowUtc: by the sun times, so it changes on the minute and not with the next
// reading; without them, as it was when the reading was made.
bool DayAt(const WeatherReading& w, ULONGLONG nowUtc);

// Current time as FILETIME ticks (UTC).
ULONGLONG NowUtc();
