#include "selftest.h"
#include "app.h"
#include "fall.h"
#include "render.h"
#include "roll.h"
#include "color.h"
#include "icons.h"
#include "settings.h"
#include "sky.h"
#include "weather.h"
#include "weatherline.h"
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>

namespace {

constexpr ULONGLONG kSec = 10000000ULL, kMin = 60 * kSec, kHour = 60 * kMin;

ULONGLONG ToTicks(const FILETIME& ft) { return ((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime; }
FILETIME ToFileTime(ULONGLONG t) { return { (DWORD)t, (DWORD)(t >> 32) }; }

// The line shows the sunrise/sunset icons as private-use placeholders; make them readable in text.
std::wstring Visible(std::wstring s) {
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == kSunriseIcon || s[i] == kSunsetIcon || icon::IsDrawn(s[i])) {
            const wchar_t* name = s[i] == kSunriseIcon ? L"[sunrise]" : s[i] == kSunsetIcon ? L"[sunset]" : icon::Name(s[i]);
            s.replace(i, 1, name);
            i += wcslen(name) - 1;
        }
    }
    return s;
}

std::wstring Fmt(const wchar_t* fmt, ...) {
    wchar_t buf[512];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, _TRUNCATE, fmt, ap);
    va_end(ap);
    return buf;
}

// UTC ticks as "YYYY-MM-DD HH:MM" in the PC's local zone, or at a fixed offset (seconds from UTC).
std::wstring LocalStr(ULONGLONG utc) {
    if (!utc) return L"-";
    const FILETIME ft = ToFileTime(utc);
    SYSTEMTIME u{}, l{};
    if (!FileTimeToSystemTime(&ft, &u) || !SystemTimeToTzSpecificLocalTime(nullptr, &u, &l)) return L"?";
    return Fmt(L"%04d-%02d-%02d %02d:%02d", l.wYear, l.wMonth, l.wDay, l.wHour, l.wMinute);
}
std::wstring AtOffsetStr(ULONGLONG utc, int offsetSec) {
    if (!utc) return L"-";
    const FILETIME ft = ToFileTime((ULONGLONG)((LONGLONG)utc + (LONGLONG)offsetSec * (LONGLONG)kSec));
    SYSTEMTIME u{};
    if (!FileTimeToSystemTime(&ft, &u)) return L"?";
    return Fmt(L"%04d-%02d-%02d %02d:%02d", u.wYear, u.wMonth, u.wDay, u.wHour, u.wMinute);
}
std::wstring OffsetName(int sec) {
    const int a = sec < 0 ? -sec : sec;
    return Fmt(L"UTC%c%d:%02d", sec < 0 ? L'-' : L'+', a / 3600, a % 3600 / 60);
}

std::string Utf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

// One gallery entry: a reading, the settings/units/time to format it with, and what came out.
struct Case {
    std::wstring label;
    WeatherReading w;
    Settings s;
    bool fahrenheit = false;
    ULONGLONG now = 0;
    bool expectEmpty = false;
    std::wstring line;       // FormatWeatherLine result (everything that is due)
    std::wstring fitted;     // what the clock shows: extras left out until it fits WeatherMaxWidth
    unsigned dropped = 0;
    std::wstring media;      // now-playing line drawn under the weather line ("" = none)
    float mediaAlpha = 1;    // < 1: paused (dimmed)
    float fullRatio = 0, fittedRatio = 0;   // line width / time width (all-zero digits), in %
    std::wstring error;      // non-empty: a fetch that failed (label-only row)
    std::wstring detail;     // extra lines for the report (real cities)
};

struct Builder {
    ULONGLONG now;            // synthetic "current time"
    std::vector<Case> cases;

    // A plausible reading with every optional extra off; tests switch on what they exercise.
    WeatherReading Base() const {
        WeatherReading w;
        w.valid = true;
        w.place = L"Fakeville";
        w.temp = 14; w.high = 17; w.low = 9;
        w.code = 0; w.isDay = true;
        w.rainChance = -1;
        w.fetchedUtc = ToFileTime(now - 10 * kMin);
        return w;
    }
    Settings Defaults() const {
        Settings s;
        s.weatherCity = L"Fakeville";
        s.adaptiveLegibility = false;   // no wallpaper here; and its shadow room would make the galleries too tall to save
        s.shadowStyle = L"single";      // (the layers need more room too: CheckShadow looks at them)
        return s;
    }
    void Add(const std::wstring& label, const WeatherReading& w, const Settings& s, bool f = false, bool expectEmpty = false,
             ULONGLONG at = 0) {
        Case c;
        c.label = label; c.w = w; c.s = s; c.fahrenheit = f; c.expectEmpty = expectEmpty;
        c.now = at ? at : now;
        cases.push_back(std::move(c));
    }
    void Add(const std::wstring& label, const WeatherReading& w, bool f = false, bool expectEmpty = false) {
        Add(label, w, Defaults(), f, expectEmpty);
    }
};

void BuildSynthetic(Builder& b) {
    const ULONGLONG now = b.now;

    // Every WMO family, day and night.
    struct Code { int code; const wchar_t* name; };
    const Code codes[] = { { 0, L"clear" }, { 1, L"mainly clear" }, { 2, L"partly cloudy" }, { 3, L"overcast" }, { 45, L"fog" },
                           { 61, L"rain" }, { 80, L"showers" }, { 71, L"snow" }, { 95, L"thunderstorm" } };
    for (bool day : { true, false })
        for (const Code& c : codes) {
            WeatherReading w = b.Base();
            w.code = c.code; w.isDay = day;
            b.Add(Fmt(L"code %d %s, %s", c.code, c.name, day ? L"day" : L"night"), w);
        }

    // Temperatures (typographic minus, zero, single/double digit).
    const struct { double t, hi, lo; } temps[] = { { -12, -8, -15 }, { -3, 0, -6 }, { 0, 3, -2 }, { 9, 12, 4 }, { 23, 26, 17 }, { 38, 41, 27 } };
    for (const auto& t : temps) {
        WeatherReading w = b.Base();
        w.temp = t.t; w.high = t.hi; w.low = t.lo;
        b.Add(Fmt(L"temp %g (high %g, low %g)", t.t, t.hi, t.lo), w);
    }
    const struct { double t, hi, lo; } ftemps[] = { { 101, 106, 88 }, { -4, 2, -10 } };
    for (const auto& t : ftemps) {
        WeatherReading w = b.Base();
        w.fahrenheit = true;
        w.temp = t.t; w.high = t.hi; w.low = t.lo;
        b.Add(Fmt(L"Fahrenheit %g (high %g, low %g)", t.t, t.hi, t.lo), w, true);
    }

    // Feels-like: hidden below the difference threshold (2), shown at or above it.
    const struct { double t, a; } feels[] = { { 3, 2 }, { 3, 1.5 }, { 3, 1 }, { 3, -2 }, { 30, 35 } };
    for (const auto& f : feels) {
        WeatherReading w = b.Base();
        w.temp = f.t; w.hasApparent = true; w.apparent = f.a;
        b.Add(Fmt(L"feels-like: temp %g, apparent %g (diff %g, %s)", f.t, f.a, std::abs(f.a - f.t), std::abs(f.a - f.t) >= 2 ? L"shown" : L"hidden"), w);
    }
    {
        WeatherReading w = b.Base();
        w.temp = 3; w.hasApparent = true; w.apparent = -2;
        Settings s = b.Defaults(); s.feelsLike = false;
        b.Add(L"feels-like switched off (FeelsLike=0), temp 3, apparent -2", w, s);
    }

    // Wind.
    {
        WeatherReading w = b.Base();
        w.hasWind = true; w.windSpeed = 12; w.windDir = 200;
        b.Add(L"wind 12 km/h S (below 20, hidden)", w);
        w.windSpeed = 20; w.windDir = 180;
        b.Add(L"wind 20 km/h from 180 (threshold, shown)", w);
        w.windSpeed = 35; w.windDir = 315;
        b.Add(L"wind 35 km/h from 315 (NW)", w);
        w.windSpeed = 48; w.windDir = 0;
        b.Add(L"wind 48 km/h from 0 (N)", w);
        w.fahrenheit = true; w.temp = 61; w.high = 66; w.low = 50;
        w.windSpeed = 60; w.windDir = 90;
        b.Add(L"wind 60 mph from 90 (E), Fahrenheit", w, true);
    }

    // Rain: chance within RainHours (6), time of the hour where the maximum occurs.
    {
        // Start of the synthetic local hour: "now" is 14:20 local, so 14:00.
        const ULONGLONG hour = now - 20 * kMin;
        WeatherReading w = b.Base();
        w.rainChance = 20; w.rainAtUtc = hour + 3 * kHour;
        b.Add(L"rain 20% in 3 h (below 30, hidden)", w);
        w.rainChance = 30; w.rainAtUtc = hour + kHour;
        b.Add(L"rain 30% in 1 h (threshold, shown)", w);
        w.rainChance = 60; w.rainAtUtc = hour + 2 * kHour;
        b.Add(L"rain 60% in 2 h", w);
        w.rainChance = 90; w.rainAtUtc = hour;
        b.Add(L"rain 90% now (start of the current hour)", w);
        w.rainChance = 75; w.rainAtUtc = hour + 8 * kHour;
        b.Add(L"rain 75% in 8 h (beyond RainHours 6, hidden)", w);
    }

    // Sun: next event within SunHours (3).
    {
        WeatherReading w = b.Base();
        w.sunUtc[0] = now + 90 * kMin;  w.sunUtc[1] = now + 13 * kHour;
        w.sunUtc[2] = now + 25 * kHour + 30 * kMin; w.sunUtc[3] = now + 37 * kHour;
        b.Add(L"sun: sunrise in 1.5 h (shown)", w);
        w.sunUtc[0] = now - 8 * kHour;  w.sunUtc[1] = now + 2 * kHour;
        w.sunUtc[2] = now + 16 * kHour; w.sunUtc[3] = now + 26 * kHour;
        b.Add(L"sun: sunset in 2 h (shown)", w);
        w.sunUtc[0] = now - 5 * kHour;  w.sunUtc[1] = now + 7 * kHour;
        w.sunUtc[2] = now + 19 * kHour; w.sunUtc[3] = now + 31 * kHour;
        b.Add(L"sun: sunset in 7 h (beyond 3 h, hidden)", w);
        w.sunUtc[0] = w.sunUtc[1] = w.sunUtc[2] = w.sunUtc[3] = 0;
        b.Add(L"sun: polar (all sun times 0, nothing)", w);
        w.sunUtc[0] = now - 8 * kHour;  w.sunUtc[1] = now + 2 * kHour;
        w.sunUtc[2] = now + 16 * kHour; w.sunUtc[3] = now + 26 * kHour;
        Settings s = b.Defaults(); s.sunTimes = false;
        b.Add(L"sun: sunset in 2 h but SunTimes=0 (hidden)", w, s);
    }

    // Longest line: everything at once, then the 12-hour variants.
    {
        WeatherReading w = b.Base();
        w.code = 95; w.temp = -3; w.high = 1; w.low = -8;
        w.hasApparent = true; w.apparent = -9;
        w.hasWind = true; w.windSpeed = 52; w.windDir = 225;
        w.rainChance = 90; w.rainAtUtc = now - 20 * kMin + 2 * kHour;   // now is 14:20 local, so 16:00
        w.sunUtc[0] = now - 8 * kHour;  w.sunUtc[1] = now + 2 * kHour;
        w.sunUtc[2] = now + 16 * kHour; w.sunUtc[3] = now + 26 * kHour;
        b.Add(L"all extras at once (longest line)", w);
        Settings s = b.Defaults(); s.hour24 = false;
        b.Add(L"12-hour: all extras", w, s);
        s.showAmPm = true;
        b.Add(L"12-hour with AM/PM: all extras", w, s);
        s.leadingZero = false;
        b.Add(L"12-hour with AM/PM, no leading zero: all extras", w, s);
    }

    // Busy days: two or three extras, to see which ones give way first.
    {
        WeatherReading w = b.Base();
        w.code = 61; w.temp = 4; w.high = 7; w.low = 1;
        w.hasApparent = true; w.apparent = -1;
        w.hasWind = true; w.windSpeed = 45; w.windDir = 270;
        w.rainChance = 80; w.rainAtUtc = now - 20 * kMin + kHour;
        WeatherReading x = w; x.hasApparent = false;
        b.Add(L"busy: rain + wind", x);
        x = w; x.rainChance = -1;
        b.Add(L"busy: feels + wind", x);
        b.Add(L"busy: rain + feels + wind", w);
        x = w; x.sunUtc[0] = now - 8 * kHour; x.sunUtc[1] = now + kHour; x.sunUtc[2] = now + 16 * kHour; x.sunUtc[3] = now + 26 * kHour;
        x.rainChance = -1;
        b.Add(L"busy: feels + wind + sunset", x);
        x.temp = -12; x.apparent = -21; x.high = -9; x.low = -18;
        b.Add(L"busy: cold, feels + wind + sunset (wide negatives)", x);
    }

    // Moon phases on a clear night, a quarter synodic month apart in eighths; then the southern hemisphere.
    {
        WeatherReading w = b.Base();
        w.isDay = false;
        const ULONGLONG kDay = 24 * kHour;
        for (int i = 0; i < 8; ++i) {
            const ULONGLONG at = now + (ULONGLONG)(i * 29.530588853 / 8.0 * (double)kDay);
            w.fetchedUtc = ToFileTime(at - 10 * kMin);
            b.Add(Fmt(L"clear night, moon phase step %d (north)", i), w, b.Defaults(), false, false, at);
        }
        w.latitude = -33.9;   // Sydney
        const ULONGLONG at = now + (ULONGLONG)(2 * 29.530588853 / 8.0 * (double)kDay);
        w.fetchedUtc = ToFileTime(at - 10 * kMin);
        b.Add(L"clear night, same phase as step 2 seen from the south (mirrored)", w, b.Defaults(), false, false, at);
        Settings big = b.Defaults();   // the dark half of the moon in front takes more room
        big.weatherSize = 60;
        b.Add(L"the same with WeatherSize=60", w, big, false, false, at);
    }

    // UV and air quality.
    {
        WeatherReading w = b.Base();
        w.uvIndex = 5.4; b.Add(L"UV 5 (below 6, hidden)", w);
        w.uvIndex = 7.2; b.Add(L"UV 7", w);
        w.uvIndex = -1;
        w.euAqi = 45; b.Add(L"EU AQI 45 (moderate, hidden)", w);
        w.euAqi = 65; b.Add(L"EU AQI 65: Air poor", w);
        w.euAqi = 85; b.Add(L"EU AQI 85: Air very poor", w);
        w.euAqi = 120; b.Add(L"EU AQI 120: Air extremely poor", w);
        WeatherReading f = w; f.fahrenheit = true; f.temp = 70; f.high = 75; f.low = 60;
        f.usAqi = 160; b.Add(L"US AQI 160 (Fahrenheit): Air unhealthy", f, true);
        w.euAqi = 70; w.uvIndex = 8; w.hasApparent = true; w.apparent = 8; w.rainChance = 70; w.rainAtUtc = now - 20 * kMin + kHour;
        w.hasWind = true; w.windSpeed = 40; w.windDir = 300;
        b.Add(L"busy: rain + feels + air + UV + wind (air ranks above UV and wind)", w);
    }

    // Without the day's high and low (HighLow=0), alone and with extras around where they were.
    {
        WeatherReading w = b.Base();
        Settings s = b.Defaults();
        s.highLow = false;
        b.Add(L"no high and low", w, s);
        w.code = 61;
        w.hasApparent = true; w.apparent = 8; w.hasWind = true; w.windSpeed = 45; w.windDir = 270;
        b.Add(L"no high and low: feels + wind", w, s);
    }

    // Now-playing line under the weather line (and alone, without weather).
    {
        WeatherReading w = b.Base();
        Case* c;
        b.Add(L"now playing: short", w); c = &b.cases.back();
        c->media = std::wstring(1, icon::Music) + L"\u2002Travis Scott \u2014 RHYNO";
        b.Add(L"now playing: long title (cut with an ellipsis)", w); c = &b.cases.back();
        c->media = std::wstring(1, icon::Music) +
                   L"\u2002Godspeed You! Black Emperor \u2014 Storm: Lift Yr. Skinny Fists Like Antennas to Heaven";
        b.Add(L"now playing: many artists, the song first (the artists are cut)", w); c = &b.cases.back();
        c->media = std::wstring(1, icon::Music) + L"\u2002" +
                   TrackLine(L"Low Tide", L"Field Notes, The Paper Lanterns, Northern Line & Harbour Lights", L"title-artist");
        b.Add(L"now playing: title only (no artist)", w); c = &b.cases.back();
        c->media = std::wstring(1, icon::Music) + L"\u2002Lofi beats to study to";
        b.Add(L"now playing: paused (dimmed to 50%)", w); c = &b.cases.back();
        c->media = std::wstring(1, icon::Music) + L"\u2002Travis Scott \u2014 RHYNO";
        c->mediaAlpha = 0.5f;
    }

    // The same busy line at different WeatherMaxWidth settings (what is kept, and the spacing).
    {
        WeatherReading w = b.Base();
        w.code = 61; w.temp = 4; w.high = 7; w.low = 1;
        w.hasApparent = true; w.apparent = -1;
        w.hasWind = true; w.windSpeed = 45; w.windDir = 270;
        w.rainChance = 80; w.rainAtUtc = now - 20 * kMin + kHour;
        w.uvIndex = 7; w.euAqi = 65;
        w.sunUtc[0] = now - 8 * kHour; w.sunUtc[1] = now + kHour; w.sunUtc[2] = now + 16 * kHour; w.sunUtc[3] = now + 26 * kHour;
        for (double mw : { 100.0, 130.0, 150.0, 180.0, 250.0 }) {
            Settings s = b.Defaults();
            s.weatherMaxWidth = mw;
            b.Add(Fmt(L"WeatherMaxWidth=%.0f: rain + feels + air + UV + wind + sunset", mw), w, s);
        }
    }

    // Lines that must come out empty.
    {
        WeatherReading w = b.Base();
        w.fetchedUtc = ToFileTime(now - 4 * kHour);
        b.Add(L"stale reading (fetched 4 h ago)", w, false, true);
        w.fetchedUtc = ToFileTime(now - (3 * kHour - kMin));
        b.Add(L"fresh enough reading (fetched 2 h 59 min ago, shown)", w);
        w = b.Base();
        b.Add(L"wrong units: reading Celsius, Fahrenheit requested", w, true, true);
        w.fahrenheit = true; w.temp = 57;
        b.Add(L"wrong units: reading Fahrenheit, Celsius requested", w, false, true);
        w = b.Base();
        w.valid = false;
        b.Add(L"invalid reading", w, false, true);
        w = b.Base();
        Settings s = b.Defaults(); s.showWeather = false;
        b.Add(L"showWeather=0 for this monitor", w, s, false, true);
    }
}

struct City { const wchar_t* name; bool fahrenheit; };

void BuildReal(Builder& b, ULONGLONG nowReal) {
    const City cities[] = { { L"Lisbon", false }, { L"Tokyo", false }, { L"New York", true }, { L"Reykjavik", false },
                            { L"Sydney", false }, { L"Tromsø", false }, { L"Kolkata", false } };
    for (const City& c : cities) {
        Case cs;
        cs.s = b.Defaults();
        cs.s.weatherCity = c.name;
        cs.fahrenheit = c.fahrenheit;
        WeatherRequest req;
        req.city = c.name; req.fahrenheit = c.fahrenheit; req.rainHours = (int)cs.s.rainHours;
        WeatherReading w;
        std::wstring err;
        if (!WeatherFetchOnce(req, w, err)) {
            cs.label = Fmt(L"%s: fetch failed: %s", c.name, err.c_str());
            cs.error = err.empty() ? L"unknown error" : err;
            b.cases.push_back(std::move(cs));
            continue;
        }
        if (!w.fetchedUtc.dwHighDateTime && !w.fetchedUtc.dwLowDateTime) w.fetchedUtc = ToFileTime(nowReal);   // fetched just now
        cs.w = w;
        cs.now = NowUtc();   // after the fetch: the reading must not look like it comes from the future
        cs.label = Fmt(L"%s (%s), %s%s", c.name, w.place.c_str(), OffsetName(w.utcOffset).c_str(), c.fahrenheit ? L", Fahrenheit" : L"");
        cs.detail = Fmt(L"    reading: temp %g high %g low %g code %d isDay %d apparent %s%g wind %s%g@%d rain %d%% at %s\r\n"
                        L"    place offset %s; sun events (PC local | location local):\r\n",
                        w.temp, w.high, w.low, w.code, w.isDay ? 1 : 0, w.hasApparent ? L"" : L"(n/a) ", w.apparent,
                        w.hasWind ? L"" : L"(n/a) ", w.windSpeed, w.windDir, w.rainChance, LocalStr(w.rainAtUtc).c_str(),
                        OffsetName(w.utcOffset).c_str());
        const wchar_t* names[4] = { L"sunrise", L"sunset ", L"sunrise", L"sunset " };
        for (int i = 0; i < 4; ++i)
            cs.detail += Fmt(L"      %s  %s  |  %s\r\n", names[i], LocalStr(w.sunUtc[i]).c_str(), AtOffsetStr(w.sunUtc[i], w.utcOffset).c_str());
        b.cases.push_back(std::move(cs));
    }
}

// AdaptiveLegibility over wallpapers from black to white: it may strengthen a shadow that is on (never bring back
// one that is off) and change the colour, never the opacity someone set, and does nothing when off.
// And the opacity the settings window names is as readable as it says.
bool CheckLegibility(std::wstring& report) {
    size_t n = 0, bad = 0, helped = 0;
    for (int lo = 0; lo <= 100; lo += 5)
        for (int hi = lo; hi <= 100; hi += 5)
            for (const double lines : { 100.0, 70.0, 1.0, 0.0 })
                for (const double clouds : { 0.0, 0.4 })
                    for (const int mode : { 0, 1, 2, 3 }) {
                        const bool adapt = mode & 1;
                        Settings s;
                        s.adaptiveLegibility = adapt;
                        s.shadow = !(mode & 2);
                        WallpaperSample ws;
                        ws.lightLo = lo; ws.lightHi = hi; ws.lightness = (lo + hi) / 2.0;
                        ws.r = ws.g = ws.b = SrgbToLinear(GreyOf(ws.lightness));
                        bool dark = ws.lightness > s.brightThreshold;
                        COLORREF color = dark ? s.darkColor : s.color;
                        const COLORREF first = color;
                        FrameLayout f;
                        f.secondaryAlpha = (float)(lines / 100);
                        f.mediaAlpha = 0.5f;
                        f.shadowLayers = clouds > 0;   // both ways of drawing it
                        f.shadow = s.shadow; f.shadowOpacity = s.shadowOpacity; f.shadowBlur = s.shadowBlur;
                        const app::Legibility leg = app::LegibleChoice(s, ws, color, dark, clouds);
                        app::ApplyLegibility(s, leg, f);
                        bool fine = f.secondaryAlpha == (float)(lines / 100) && f.mediaAlpha == 0.5f;
                        fine = fine && f.shadow == s.shadow && f.shadowOpacity >= s.shadowOpacity && f.shadowBlur >= s.shadowBlur;
                        if (!adapt) fine = fine && color == first && f.legibility == 0 && f.shadowOpacity == s.shadowOpacity;
                        const double text = GreyOf(color), a = OpacityFor(text, leg.back, kFaintRatio, dark);
                        if (a < 1) fine = fine && ContrastRatio(leg.back + (text - leg.back) * a, leg.back) > kFaintRatio - 0.01;
                        ++n;
                        bad += !fine;
                        helped += f.legibility > 0;
                    }
    report += Fmt(L"    %s  %zu cases, a stronger shadow in %zu, the opacity as set in all, %zu wrong\r\n", bad ? L"FAIL" : L"ok  ", n, helped, bad);
    return !bad;
}

// The shadow in layers: tuned values keep the single one, Adapt never weakens it, it fits in the frame, darkens only
// (black stays black), helps the small lines more than the single one on a busy wallpaper, and is gone with Shadow=0.
bool CheckShadow(ClockRenderer& r, std::wstring& report) {
    bool all = true;
    auto check = [&](bool ok, const std::wstring& what) { all = all && ok; report += Fmt(L"    %s  %s\r\n", ok ? L"ok  " : L"FAIL", what.c_str()); };
    Settings s, tuned, forced;
    tuned.shadowBlur = 8;
    forced.shadowBlur = 8; forced.shadowStyle = L"Layers";
    Settings single;
    single.shadowStyle = L"single";
    check(ShadowInLayers(s) && !ShadowInLayers(tuned) && ShadowInLayers(forced) && !ShadowInLayers(single), L"shadow: in layers by default, single where its values were changed or ShadowStyle says so");

    bool stronger = true;
    for (double size = 10; size <= 300; size += 10)
        for (double need = 0; need < 0.95; need += 0.1) {
            const ShadowPair a = ShadowOf(size, 30, 6, 1, need), b = ShadowOf(size, 30, 6, 1, need + 0.1);
            stronger = stronger && b.wide.opacity > a.wide.opacity && b.tight.opacity > a.tight.opacity && b.wide.gain > a.wide.gain;
        }
    check(stronger, L"shadow: the more a wallpaper needs, the stronger");

    // Mean shadow opacity 1 to 3 px beside the weather line, for a frame drawn with `st` at a full need.
    struct Seen { double beside = 0; int edge = 0, colour = 0; double ms = 0; bool drawn = false; };
    auto look = [&](Settings st, bool on) {
        Seen seen;
        st.shadow = on;
        FrameLayout f;
        if (!r.Prepare(st, 120, L"Wednesday, December 23", L"14:20", L"15\u00B0  feels 13\u00B0", f)) return seen;
        app::Legibility leg;
        leg.need = 1;
        app::ApplyLegibility(st, leg, f);
        FrameLayout bare = f;
        bare.shadow = false;
        std::vector<BYTE> px, ink;
        auto text = r.RenderFrame(bare, RGB(255, 255, 255), false, false, 0u, true, false);
        if (!text || !r.ReadFrame(text.Get(), ink)) return seen;
        LARGE_INTEGER hz, t0{}, t1;
        QueryPerformanceFrequency(&hz);
        constexpr int kRuns = 10;
        for (int i = 0; i <= kRuns; ++i) {   // the first one, which builds the shaders, isn't timed
            if (i == 1) QueryPerformanceCounter(&t0);
            auto bmp = r.RenderFrame(f, RGB(255, 255, 255), false);
            if (!bmp || !r.ReadFrame(bmp.Get(), px)) return seen;
        }
        QueryPerformanceCounter(&t1);
        seen.ms = (t1.QuadPart - t0.QuadPart) * 1000.0 / hz.QuadPart / kRuns;
        // The shadow alone: the same frame in black, where only the text would show a colour if the shadow had one.
        auto dark = r.RenderFrame(f, RGB(0, 0, 0), false);
        std::vector<BYTE> black;
        if (!dark || !r.ReadFrame(dark.Get(), black)) return seen;
        const int W = f.g.width, H = f.g.height;
        auto a = [&](const std::vector<BYTE>& p, int x, int y) { return (int)p[((size_t)y * W + x) * 4 + 3]; };
        double sum = 0;
        size_t n = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                for (int c = 0; c < 3; ++c) seen.colour = std::max(seen.colour, (int)black[((size_t)y * W + x) * 4 + c]);
                if (!x || !y || x == W - 1 || y == H - 1) { seen.edge = std::max(seen.edge, a(px, x, y)); continue; }
                if (x < 3 || y < 3 || x >= W - 3 || y >= H - 3 || a(ink, x, y)) continue;
                bool close = false;
                for (int dy = -3; dy <= 3 && !close; ++dy)
                    for (int dx = -3; dx <= 3 && !close; ++dx) close = a(ink, x + dx, y + dy) > 128;
                if (close) { sum += a(px, x, y) / 255.0; ++n; }
            }
        seen.beside = n ? sum / n : 0;
        seen.drawn = true;
        return seen;
    };
    const Seen layers = look(s, true), one = look(single, true), none = look(s, false);
    check(layers.drawn && one.drawn && none.drawn, L"shadow: drawn");
    check(none.beside == 0, L"shadow: none with Shadow=0");
    check(layers.colour == 0 && one.colour == 0, L"shadow: black stays black");
    check(layers.edge <= 2, Fmt(L"shadow: fades out inside the frame (%d of 255 left at its edge)", layers.edge));
    check(layers.beside > one.beside * 1.3, Fmt(L"shadow: beside the weather line on a busy wallpaper %.0f%% dark in layers, %.0f%% as a single one", layers.beside * 100, one.beside * 100));
    report += Fmt(L"          drawing the clock and reading it back: %.1f ms in layers, %.1f ms single, %.1f ms without\r\n", layers.ms, one.ms, none.ms);
    return all;
}

// Which weather effect each setting and weather gives (FxKindFor).
bool CheckEffects(std::wstring& report) {
    using K = weatherfx::Kind;
    using St = weatherfx::Style;
    struct Row { const wchar_t* what; int code; bool day, sun; const wchar_t *style, *force; K kind; St drawn; bool asDay; };   // code -1: no reading
    static const Row kRows[] = {
        { L"clear day, sun off", 0, true, false, L"smooth", L"", K::None, St::Smooth, true },
        { L"clear night, sun off", 0, false, false, L"paper", L"", K::None, St::Paper, false },
        { L"clear day", 0, true, true, L"smooth", L"", K::Sun, St::Smooth, true },
        { L"clear night", 0, false, true, L"smooth", L"", K::Sun, St::Smooth, false },
        { L"clear day, paper", 0, true, true, L"paper", L"", K::Sun, St::Paper, true },
        { L"clear night, paper", 0, false, true, L"Paper", L"", K::Sun, St::Paper, false },
        { L"no reading, sun on", -1, true, true, L"paper", L"", K::None, St::Paper, true },
        { L"mainly clear, sun on", 1, true, true, L"smooth", L"", K::Clouds, St::Smooth, true },
        { L"forced sun at night, sun off", 63, false, false, L"smooth", L"sun", K::Sun, St::Smooth, true },
        { L"forced sun, no reading, paper", -1, true, false, L"paper", L"sun", K::Sun, St::Paper, true },
        { L"forced moon by day, sun off", 63, true, false, L"smooth", L"moon", K::Sun, St::Smooth, false },
        { L"forced moon, no reading, paper", -1, true, false, L"paper", L"moon", K::Sun, St::Paper, false },
        { L"forced rain on a clear day", 0, true, true, L"smooth", L"rain", K::Rain, St::Smooth, true },
        { L"forced hail", 0, true, false, L"smooth", L"hail", K::Rain, St::Smooth, true },
        { L"unknown style", 73, true, false, L"cardboard", L"", K::Snow, St::Smooth, true },
        { L"unknown forced effect", 45, false, false, L"paper", L"frogs", K::Fog, St::Paper, false },
    };
    static const wchar_t* const kNames[] = { L"none", L"clouds", L"rain", L"snow", L"fog", L"sun" };
    bool ok = true;
    for (const Row& r : kRows) {
        Settings s;
        s.weatherEffects = true;
        s.weatherEffectsSun = r.sun;
        s.weatherEffectsStyle = r.style;
        s.weatherEffectsForce = r.force;
        WeatherReading wr;
        wr.valid = true; wr.code = r.code; wr.isDay = r.day;
        weatherfx::Params p;
        app::FxKindFor(s, r.code >= 0 ? &wr : nullptr, p);
        const bool good = p.kind == r.kind && p.style == r.drawn && p.isDay == r.asDay;
        ok = ok && good;
        report += Fmt(L"    %s  %s: %s, %s, %s\r\n", good ? L"ok  " : L"FAIL", r.what, kNames[(int)p.kind],
                      p.style == St::Paper ? L"paper" : L"smooth", p.isDay ? L"day" : L"night");
    }
    // Sunset and sunrise since the reading was made: the sky follows them, not the reading.
    struct Turned { const wchar_t* what; bool day; double nextHours; bool rises, asDay; };   // nextHours: until the next sunrise or sunset
    static const Turned kTurned[] = { { L"the sun set since", true, 12, true, false }, { L"the sun rose since", false, 9, false, true },
                                      { L"before sunset", true, 0.1, false, true }, { L"no sun times", false, 0, false, false } };
    for (const Turned& t : kTurned) {
        Settings s;
        s.weatherEffects = s.weatherEffectsSun = true;
        WeatherReading wr;
        wr.valid = true; wr.code = 0; wr.isDay = t.day;
        if (t.nextHours > 0) wr.sunUtc[t.rises ? 0 : 1] = NowUtc() + (ULONGLONG)(t.nextHours * 36e9);
        weatherfx::Params p;
        app::FxKindFor(s, &wr, p);
        const bool good = p.kind == K::Sun && p.isDay == t.asDay;
        ok = ok && good;
        report += Fmt(L"    %s  %s: %s\r\n", good ? L"ok  " : L"FAIL", t.what, p.isDay ? L"day" : L"night");
    }
    // The debug menu's fixed time: the sky of that hour, with the sun up from 07:00 to 19:00 here.
    struct Fixed { const wchar_t* time; bool on; int shown; bool asDay; };   // shown: minutes after midnight, -1 = the real time
    static const Fixed kFixed[] = { { L"03:00", true, 180, false }, { L"12:30", true, 750, true }, { L"23:59", true, 1439, false },
                                    { L"25:00", true, -1, false }, { L"12:30", false, -1, false } };
    {
        const Settings kept = app::g_s;
        auto fix = [](const wchar_t* time, bool on) {
            app::g_s.debugMode = on;
            app::g_s.debugTimeOn = true;
            app::g_s.debugTime = time;
        };
        WeatherReading wr;
        wr.valid = true; wr.code = 0;
        fix(L"07:00", true);
        wr.sunUtc[0] = app::ClockNow();
        fix(L"19:00", true);
        wr.sunUtc[1] = app::ClockNow();
        for (const Fixed& f : kFixed) {
            fix(f.time, f.on);
            Settings s;
            s.weatherEffects = s.weatherEffectsSun = true;
            weatherfx::Params p;
            app::FxKindFor(s, &wr, p);
            SYSTEMTIME t;
            const ULONGLONG before = NowUtc(), now = app::ClockNow(&t);
            const bool good = f.shown >= 0 ? t.wHour * 60 + t.wMinute == f.shown && p.isDay == f.asDay
                                           : now >= before && now - before < 600000000;   // (the real time: just now)
            ok = ok && good;
            report += Fmt(L"    %s  fixed time %s%s: %02d:%02d, %s\r\n", good ? L"ok  " : L"FAIL", f.time, f.on ? L"" : L", debug mode off",
                          t.wHour, t.wMinute, p.isDay ? L"day" : L"night");
        }
        app::g_s = kept;
    }
    // The debug menu's full weather line: every extra, also with every threshold at its highest, and the moon asked for.
    for (const bool fahrenheit : { false, true })
        for (const bool strict : { false, true })
            for (const bool day : { false, true }) {
                Settings s;
                if (strict) { s.feelsLikeDiff = 50; s.windThreshold = 500; s.rainThreshold = 100; s.rainHours = 1; s.uvThreshold = 20; s.sunHours = 0.5; }
                const ULONGLONG now = NowUtc();
                WeatherReading wr = MadeUpReading(now, s, fahrenheit, 0, day);
                wr.moon = 2;
                unsigned shown = 0;
                const std::wstring line = FormatWeatherLine(wr, now, s, fahrenheit, 0, &shown);
                const bool good = shown == (kExtraFeels | kExtraWind | kExtraRain | kExtraSun | kExtraAir | kExtraUv) && !line.empty() &&
                                  line[0] == (day ? icon::Clear : (wchar_t)(icon::MoonPhase0 + 2));
                ok = ok && good;
                report += Fmt(L"    %s  full weather line, %s, %s%s: extras %02X\r\n", good ? L"ok  " : L"FAIL", fahrenheit ? L"F" : L"C",
                              day ? L"day" : L"night", strict ? L", highest thresholds" : L"", shown);
            }
    // The moon on days of a known phase, UTC.
    struct Moon { WORD year, month, day, hour; double phase; };
    static const Moon kMoons[] = { { 2024, 4, 8, 18, 0 }, { 2025, 3, 14, 7, 0.5 }, { 2025, 9, 7, 18, 0.5 }, { 2026, 8, 12, 18, 0 } };   // (eclipses)
    for (const Moon& m : kMoons) {
        SYSTEMTIME st{};
        st.wYear = m.year; st.wMonth = m.month; st.wDay = m.day; st.wHour = m.hour;
        FILETIME ft{};
        SystemTimeToFileTime(&st, &ft);
        const ULONGLONG at = (ULONGLONG)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
        const double phase = MoonPhase(at, false), off = std::abs(phase - m.phase);
        const bool good = std::min(off, 1 - off) < 0.03 && std::abs(phase + MoonPhase(at, true) - 1) < 1e-9;
        ok = ok && good;
        report += Fmt(L"    %s  moon %d-%02d-%02d: phase %.3f\r\n", good ? L"ok  " : L"FAIL", m.year, m.month, m.day, phase);
    }
    // The codes whose drops or flakes have a look of their own.
    struct Look { int code; bool fine, hail; };
    static const Look kLooks[] = { { 53, true, false }, { 77, true, false }, { 63, false, false }, { 95, false, false }, { 96, false, true }, { 99, false, true } };
    for (const auto& [code, fine, hail] : kLooks) {
        Settings s;
        s.weatherEffects = true;
        WeatherReading wr;
        wr.valid = true; wr.code = code; wr.isDay = true;
        weatherfx::Params p;
        app::FxKindFor(s, &wr, p);
        const bool good = p.fine == fine && p.hail == hail;
        ok = ok && good;
        report += Fmt(L"    %s  code %d:%s%s\r\n", good ? L"ok  " : L"FAIL", code, p.fine ? L" fine" : L"", p.hail ? L" hail" : L"");
    }
    return ok;
}

// The painted pictures of the sun, the Paper style and what falls: something in each, premultiplied, and clear at the
// sides, where the compositor's edge would show.
bool CheckSky(std::wstring& report) {
    using namespace weatherfx;
    bool ok = true;
    auto check = [&](const wchar_t* what, int w, int h, const std::vector<SkySprite>& sprites) {
        size_t bad = sprites.empty(), px = 0;
        for (const SkySprite& s : sprites) {
            const CloudPicture& p = s.pic;
            bool some = false, fine = p.w > 0 && p.h > 0 && p.px.size() == size_t(p.w) * p.h && s.q > 0 && s.q <= 1;
            for (int y = 0; fine && y < p.h; ++y)
                for (int x = 0; x < p.w; ++x) {
                    const uint32_t v = p.px[size_t(y) * p.w + x], a = v >> 24;
                    some = some || a;
                    if ((v & 255) > a || (v >> 8 & 255) > a || (v >> 16 & 255) > a) fine = false;
                    if (a && (x == 0 || x == p.w - 1)) fine = false;
                }
            // (a shape wholly behind its neighbours may be empty)
            if (!fine || (!some && sprites.size() < 4)) ++bad;
            px += p.px.size();
        }
        ok = ok && !bad;
        report += Fmt(L"    %s  %dx%d %s: %zu pictures, %.1f MB\r\n", bad ? L"FAIL" : L"ok  ", w, h, what, sprites.size(), px * 4 / 1048576.0);
    };
    const COLORREF fx = RGB(0xF2, 0xF5, 0xFA);
    for (const SIZE& z : { SIZE{ 1920, 1080 }, SIZE{ 1080, 1920 }, SIZE{ 640, 480 } }) {
        const int w = z.cx, h = z.cy;
        const double P = w * 1.5, u = SkyUnit(w, h);
        check(L"sun", w, h, PaintSoftSun(w, h, false, 2.5));
        for (const double phase : { 0.0, 0.2, 0.25, 0.4, 0.5, 0.75, 0.97 }) {
            check(L"moon", w, h, PaintSoftMoon(w, h, false, 2.5, phase, false, 1));
            check(L"paper moon", w, h, PaintPaperMoon(w, h, { fx, fx, 0, fx, fx, 0.3, 1, 0.1 }, 0.7, phase, true, 1));
        }
        check(L"paper sun", w, h, PaintPaperSun(w, h, true, 2.5));
        check(L"paper bolt", w, h, { PaintPaperBolt(u, fx) });
        for (const bool fog : { false, true }) {
            Rng rng(1);
            PaperFog mist;
            if (fog) mist = LayOutPaperFog(w, h, P, 1.3, rng);
            const std::vector<PaperShape> shapes = fog ? mist.wisps : LayOutPaperClouds(w, h, P, 1.6, rng);
            for (const PaperShape& s : shapes)   // (no outline cut off by the screen's top edge)
                if (s.y0 < 0) { ok = false; report += Fmt(L"    FAIL  %dx%d: a paper shape starts %.0f px above the screen\r\n", w, h, -s.y0); }
            std::vector<SkySprite> sprites;
            for (size_t i = 0; i < shapes.size(); ++i)
                sprites.push_back(PaintPaper(shapes, i, P, u, fog ? FogTone(fx, false, shapes[i].row, 2.5)
                                                                  : CloudTone(fx, false, true, shapes[i].row, 2.5)));
            check(fog ? L"paper fog" : L"paper clouds", w, h, sprites);
            for (const PaperSheet& s : mist.sheets) {
                const SkySprite pic = PaintPaperSheet(s, h, P, u, FogTone(fx, false, s.row, 2.5));
                const std::vector<uint32_t>& px = pic.pic.px;
                const size_t W = pic.pic.w;
                // Clear along its top, one flat colour along its bottom, and the same at both ends.
                bool fine = px.size() == W * pic.pic.h && pic.pic.y + pic.pic.h + pic.below == h;
                for (size_t x = 0; fine && x < W; ++x) fine = px[x] >> 24 <= 1 && px[px.size() - 1 - x] == px.back() && px.back() >> 24;
                const auto level = [&](size_t x) { int y = 0; while (y < pic.pic.h && px[y * W + x] >> 24 < px.back() >> 24) ++y; return y; };
                if (fine) fine = std::abs(level(0) - level(W - 1)) <= 1;
                ok = ok && fine;
                report += Fmt(L"    %s  %dx%d paper fog, sheet %d: %.1f MB\r\n", fine ? L"ok  " : L"FAIL", w, h, s.row, px.size() * 4 / 1048576.0);
            }
        }
    }
    // Lightning, at every setting: never under kFlashGap from one flash to the next (as the storm repeats too), and
    // about as often as asked.
    for (const double every : { 6.0, 13.0, 30.0, 60.0 }) {
        double least = 1e9, all = 0;
        size_t gaps = 0;
        for (unsigned seed = 1; seed <= 200; ++seed) {
            const Storm storm = StormFlashes(every, seed);
            for (size_t i = 0; i < storm.flashes.size(); ++i) {
                const Flash &a = storm.flashes[i], &b = storm.flashes[(i + 1) % storm.flashes.size()];
                const double gap = b.at + (i + 1 == storm.flashes.size() ? storm.period : 0) - (a.at + a.up + a.down);
                least = std::min(least, gap); all += gap; ++gaps;
            }
        }
        const double mean = gaps ? all / gaps : 0;
        const bool good = gaps && least >= kFlashGap - 1e-6 && mean > every * 0.9 && mean < every * 1.25;
        ok = ok && good;
        report += Fmt(L"    %s  lightning every %.0f s: %.1f s on average, at least %.1f s\r\n", good ? L"ok  " : L"FAIL", every, mean, least);
    }
    struct Fall { const wchar_t* what; Kind kind; Style style; bool icy, fine, hail; };
    static const Fall kFalls[] = {
        { L"rain", Kind::Rain, Style::Smooth, false, false, false }, { L"drizzle", Kind::Rain, Style::Smooth, false, true, false },
        { L"sleet", Kind::Rain, Style::Smooth, true, false, false }, { L"hail", Kind::Rain, Style::Smooth, false, false, true },
        { L"snow", Kind::Snow, Style::Smooth, false, false, false }, { L"snow grains", Kind::Snow, Style::Smooth, false, true, false },
        { L"paper rain", Kind::Rain, Style::Paper, false, false, false },
    };
    for (const Fall& f : kFalls)
        for (const float dpi : { 96.f, 288.f }) {
            Params p;
            p.kind = f.kind; p.style = f.style; p.icy = f.icy; p.fine = f.fine; p.hail = f.hail;
            p.width = 1920; p.height = 1080; p.dpi = dpi; p.windVx = 400;
            const FallScene scene = MakeFall(p, 960, 540, 0.5, false);
            std::vector<SkySprite> sprites;
            for (const CloudPicture& pic : scene.pics) {
                sprites.push_back({ pic, 0.5 });
                if (pic.w > 1024) { ok = false; report += L"    FAIL  a falling piece is wider than the atlas\r\n"; }
            }
            check(f.what, p.width, p.height, sprites);
        }
    return ok;
}

// The common resolutions, and the scalings Windows offers.
constexpr SIZE kScreens[] = {
    { 1280, 720 }, { 1280, 800 }, { 1280, 1024 }, { 1366, 768 }, { 1440, 900 }, { 1536, 1024 }, { 1600, 900 }, { 1600, 1200 }, { 1680, 1050 },
    { 1920, 1080 }, { 1920, 1200 }, { 2160, 1440 }, { 2256, 1504 }, { 2560, 1080 }, { 2560, 1440 }, { 2560, 1600 }, { 2880, 1800 },
    { 2880, 1920 }, { 3000, 2000 }, { 3072, 1920 }, { 3200, 1800 }, { 3440, 1440 }, { 3840, 1080 }, { 3840, 1600 }, { 3840, 2160 },
    { 3840, 2400 }, { 4500, 3000 }, { 5120, 1440 }, { 5120, 2160 }, { 5120, 2880 }, { 6016, 3384 }, { 7680, 2160 }, { 7680, 4320 },
    { 1707, 961 },   // (a virtual machine's window: an odd width has no middle between two pixels, half a pixel is right)
};
constexpr int kScales[] = { 100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500 };

// What rolls when a line changes (roll.h): which part, and that the part drawn by itself stands where the whole frame has
// it: else the text would jump as the transition ends.
bool CheckRoll(ClockRenderer& r, std::wstring& report) {
    bool all = true;
    auto check = [&](bool ok, const std::wstring& what) { all = all && ok; report += (ok ? L"    ok    " : L"    FAIL  ") + what + L"\r\n"; };
    static const struct { const wchar_t *was, *now, *out, *in; } kChanges[] = {
        { L"8\u00B0  H 13\u00B0", L"9\u00B0  H 13\u00B0", L"8", L"9" },                     // one number
        { L"8\u00B0  H 13\u00B0", L"\u221210\u00B0  H 13\u00B0", L"8", L"\u221210" },
        { L"H 13\u00B0  L 3\u00B0", L"H 14\u00B0  L 2\u00B0", L"13\u00B0  L 3\u00B0", L"14\u00B0  L 2\u00B0" },   // two: whole words
        { L"8\u00B0  L 3\u00B0", L"8\u00B0  L 3\u00B0  feels 5\u00B0", L"", L"  feels 5\u00B0" },     // one comes, one goes
        { L"8\u00B0  feels 5\u00B0  L 3\u00B0", L"8\u00B0  L 3\u00B0", L"feels 5\u00B0  ", L"" },
        { L"same", L"same", L"", L"" }, { L"", L"new", L"", L"new" }, { L"old", L"", L"old", L"" },
        { L"a\xD83D\xDE00z", L"a\xD83D\xDE01z", L"\xD83D\xDE00", L"\xD83D\xDE01" },         // no half characters
        { L"a\xD83D\xDE00z", L"a\xD83C\xDE00z", L"\xD83D\xDE00", L"\xD83C\xDE00" },
    };
    bool parts = true;
    for (const auto& k : kChanges) {
        const std::wstring was = k.was, now = k.now;
        const roll::Change c = roll::Changed(was, now);
        parts = parts && was.substr(c.from, c.oldTo - c.from) == k.out && now.substr(c.from, c.newTo - c.from) == k.in;
    }
    check(parts, L"roll: the part of a line that changed");

    using R = ClockRenderer;
    static const struct { R::Line line; const wchar_t* name; } kLines[] = {
        { R::kDateLine, L"date" }, { R::kTimeLine, L"time" }, { R::kWeatherLine, L"weather" }, { R::kMediaLine, L"now playing" } };
    Settings s;
    s.shadow = false;
    std::wstring wrong;
    double worstX = 0, worstY = 0;   // px; a fraction of one is only a rounding of where a glyph is drawn, and is not seen
    for (const UINT dpi : { 96u, 106u, 120u, 144u, 168u, 192u, 216u, 240u }) {
        FrameLayout f;
        const std::wstring weather = std::wstring(1, icon::Clear) + kIconGap + L"8\u00B0  H 13\u00B0  L 3\u00B0";
        if (!r.Prepare(s, dpi, L"Wednesday, December 23", L"14:20", weather, f, L"Low Tide \u2014 Field Notes")) { check(false, L"roll: a frame"); return false; }
        r.CentreLines(f);
        for (const auto& l : kLines) {
            const UINT32 len = (UINT32)weather.size(), cuts[] = { 0, l.line == R::kWeatherLine ? 2u : len, l.line == R::kWeatherLine ? 3u : len, len };
            auto draw = [&](const RECT* part, UINT32 from, UINT32 to, std::vector<BYTE>& px) {
                auto b = r.RenderFrame(f, RGB(255, 255, 255), false, l.line == R::kDateLine, l.line == R::kTimeLine ? ~0u : 0u,
                                       l.line == R::kWeatherLine, l.line == R::kMediaLine, part, from, to);
                return b && r.ReadFrame(b.Get(), px);
            };
            const int W = f.g.width, H = f.g.height;
            std::vector<BYTE> whole, px;
            bool ok = draw(nullptr, 0, ~0u, whole);
            for (int i = 0; i < 3 && ok; ++i) {
                if (cuts[i] == cuts[i + 1]) continue;
                RECT box{};
                ok = l.line == R::kTimeLine ? r.TimeBox(f, 0, (UINT32)f.timeText.size(), box) : r.LineBox(f, l.line, cuts[i], cuts[i + 1], false, box);
                const int x0 = std::max(0L, box.left), x1 = std::min((LONG)W, box.right);   // its own columns
                box = r.WithShadow(f, box);
                if (!ok || !draw(&box, cuts[i], cuts[i + 1], px)) { ok = false; break; }
                // The middle of its ink, against that of the same columns of the whole line.
                struct Ink { double n = 0, x = 0, y = 0; } a, b;
                auto count = [](Ink& k, int x, int y, BYTE v) { k.n += v; k.x += (double)v * x; k.y += (double)v * y; };
                const int w = box.right - box.left;
                for (int y = std::max(0L, box.top); y < std::min((LONG)H, box.bottom); ++y)
                    for (int x = x0; x < x1; ++x) {
                        count(a, x, y, whole[((size_t)y * W + x) * 4 + 3]);
                        count(b, x, y, px[((size_t)(y - box.top) * w + (x - box.left)) * 4 + 3]);
                    }
                if (a.n <= 0 || b.n <= 0) { ok = false; break; }
                const double dx = b.x / b.n - a.x / a.n, dy = b.y / b.n - a.y / a.n;
                if (std::fabs(dx) > std::fabs(worstX)) worstX = dx;
                if (std::fabs(dy) > std::fabs(worstY)) worstY = dy;
                if (std::fabs(dx) > 0.3 || std::fabs(dy) > 0.1 || std::fabs(b.n / a.n - 1) > 0.05)
                    wrong += Fmt(L"; %s, part %d at %u dpi: %+.2f px across, %+.2f px down, %.0f%% of the ink", l.name, i + 1, dpi, dx, dy, b.n * 100 / a.n);
            }
            if (!ok) wrong += Fmt(L"; %s at %u dpi: not drawn", l.name, dpi);
        }
    }
    check(wrong.empty(), Fmt(L"roll: a part of a line stands where it does in the whole line, at worst %+.2f px across and %+.2f px down", worstX, worstY) + wrong);
    return all;
}

// Where the clock's ink lands on a screen: on every common resolution, landscape and portrait, at every scaling
// Windows offers there, the lines are drawn as the clock draws them and placed by the clock's own DesktopPos.
//  - each line's ink is centred on the screen, and the time's colon in its place: within kTol px, as in the
//    centring test below;
//  - nothing goes over the screen's edge, or over the bitmap's;
//  - the lines keep their places: from the block's middle to each line's ink, top and bottom, is the same
//    distance at every scaling. Baselines are on whole pixels and so is the block's middle: kRows px.
bool CheckAlignment(ClockRenderer& r, const Settings& base, ULONGLONG now, std::wstring& report) {
    constexpr float kTol = 0.6f, kRows = 2.f;
    struct Look { const wchar_t *date, *time; bool h24; double offset; int code; bool media; };
    static constexpr Look kLooks[] = {
        { L"Saturday, June 27", L"14:20", true, 0, 3, false },
        { L"Friday, May 1", L"11:11", true, 0, 95, true },
        { L"Wednesday, September 30", L"20:08", true, 0, 0, true },
        { L"Tuesday, July 7", L"7:07 PM", false, 0, 71, false },
        { L"Monday, November 11", L"01:47", true, -100, 61, true },   // (HorizontalOffset; a time is up to 196 DIP wide to each side, and the narrowest screen 600)
    };
    static constexpr struct { ClockRenderer::Line line; const wchar_t* name; } kLines[] = {
        { ClockRenderer::kDateLine, L"date" }, { ClockRenderer::kTimeLine, L"time" },
        { ClockRenderer::kWeatherLine, L"weather" }, { ClockRenderer::kMediaLine, L"now playing" },
    };
    std::wstring bad;
    int n = 0, screens = 0, nBad = 0;
    float worst = 0, worstRow = 0;
    auto fail = [&](const std::wstring& what) { if (++nBad <= 20) bad += L"    FAIL  " + what + L"\r\n"; };
    float rows[std::size(kLooks)][std::size(kLines)][2]{};   // top and bottom at 500%, DIPs
    for (size_t at = std::size(kScales); at-- > 0;) {        // (from the finest)
        const int scale = kScales[at];
        const UINT dpi = 96 * scale / 100;
        const float k = scale / 100.f;
        for (size_t i = 0; i < std::size(kLooks); ++i) {
            const Look& look = kLooks[i];
            Settings s = base;
            s.hour24 = look.h24; s.horizontalOffset = look.offset;
            WeatherReading w;
            w.valid = true; w.code = look.code; w.isDay = true; w.temp = 8; w.high = 11; w.low = -3;
            w.fetchedUtc = ToFileTime(now);
            std::wstring media;
            if (look.media) media = std::wstring(1, icon::Music) + L" Bonobo \u2014 Kerala";
            FrameLayout f;
            const std::wstring name = Fmt(L"%s, %s at %d%%", look.date, look.time, scale);
            if (!PrepareFitted(r, s, dpi, look.date, look.time, &w, now, false, f, nullptr, nullptr, media)) { fail(name + L": no layout"); continue; }
            float off[std::size(kLines)]{};
            RECT ink[std::size(kLines)]{}, all{ LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN };
            for (size_t l = 0; l < std::size(kLines); ++l) {
                if (kLines[l].line == ClockRenderer::kMediaLine && !look.media) continue;
                if (!r.LineInkOffset(f, kLines[l].line, off[l], ~0u, &ink[l])) { fail(name + L": no " + kLines[l].name); continue; }
                // The time is placed by its colon.
                if (kLines[l].line == ClockRenderer::kTimeLine && f.colonIndex >= 0) {
                    if (!r.LineInkOffset(f, ClockRenderer::kTimeLine, off[l], 1u << f.colonIndex)) fail(name + L": no colon");
                    off[l] -= f.colonAt;
                }
                all = { std::min(all.left, ink[l].left), std::min(all.top, ink[l].top), std::max(all.right, ink[l].right), std::max(all.bottom, ink[l].bottom) };
                const float edge[2] = { (float)(ink[l].top - f.g.anchorY) / k, (float)(ink[l].bottom - f.g.anchorY) / k };
                for (int e = 0; e < 2; ++e) {
                    if (at + 1 == std::size(kScales)) { rows[i][l][e] = edge[e]; continue; }
                    const float moved = (edge[e] - rows[i][l][e]) * k;   // px
                    if (std::fabs(moved) > std::fabs(worstRow)) worstRow = moved;
                    if (std::fabs(moved) > kRows) fail(name + Fmt(L": the %s's %s is %+.1f px off its place", kLines[l].name, e ? L"bottom" : L"top", moved));
                }
            }
            if (all.left <= 0 || all.top <= 0 || all.right >= f.g.width || all.bottom >= f.g.height) fail(name + L": a line reaches the bitmap's edge");
            for (const SIZE& size : kScreens) {
                if (std::min(size.cx, size.cy) < 600 * k) continue;   // Windows doesn't offer that much there
                for (const bool portrait : { false, true }) {
                    const int W = portrait ? size.cy : size.cx, H = portrait ? size.cx : size.cy;
                    const RECT mon{ -W, 400, 0, 400 + H };   // (left of the main screen and a little lower: negative coordinates)
                    const POINT pos = app::DesktopPos(mon, mon, dpi, s, f.g);
                    ++screens;
                    for (size_t l = 0; l < std::size(kLines); ++l) {
                        if (!ink[l].right) continue;
                        const double middle = mon.left + W / 2.0 + look.offset * k;
                        const float o = (float)(pos.x + f.g.anchorX + off[l] * k - middle);
                        ++n;
                        if (std::fabs(o) > std::fabs(worst) && W % 2 == 0) worst = o;
                        if (std::fabs(o) > kTol + (W % 2 ? 0.5f : 0.f)) fail(name + Fmt(L" on %dx%d: the %s is %+.2f px off centre", W, H, kLines[l].name, o));
                    }
                    if (pos.x + all.left < mon.left || pos.x + all.right > mon.right || pos.y + all.top < mon.top || pos.y + all.bottom > mon.bottom)
                        fail(name + Fmt(L" on %dx%d: a line goes over the screen's edge", W, H));
                }
            }
        }
    }
    report += Fmt(L"Alignment on the screen: %d lines on %d screens (sizes x orientation x scaling x contents), worst %+.2f px off centre, "
                  L"%+.1f px off its height%s\r\n", n, screens, worst, worstRow, nBad ? Fmt(L"  UNEXPECTED: %d", nBad).c_str() : L"  OK");
    report += bad;
    return nBad == 0;
}

// The same for the other places (Position). In a corner:
//  - the lines' ink ends at the margin, within kTol px;
//  - the date, the weather and now playing are under the time, in that order, and don't touch;
//  - the time and the weather stay where they are whatever comes and goes, also at another minute; a digit whose ink
//    is not as wide as a 0's may then end a little off the margin, on the right of the time;
//  - the lines keep their places at every scaling: kRows px, as above;
//  - everything is on the screen and clear of the taskbar, on any side, on every screen;
//  - on the narrowest screen a scaling allows, a long weather line and title give way, and on one a little
//    wider that title still ends at the margin.
// In the centre it is today's layout, with the date and time in the middle of the screen.
bool CheckPlaces(ClockRenderer& r, const Settings& base, ULONGLONG now, std::wstring& report) {
    constexpr float kTol = 0.6f, kRows = 2.f, kInside = 3.6f, kOutside = 1.5f;   // (the last two: DIPs, a 1's and a 4's ink against a 0's)
    using CR = ClockRenderer;
    // other: a time with the same first digit; moon: a clear night with a half moon, its dark half in front; sun: a sunset is due
    struct Look { const wchar_t *date, *time, *other; bool moon = false, sun = false; };
    static constexpr Look kLooks[] = {
        { L"Wednesday, December 23", L"14:20", L"11:11", false, true },
        { L"Friday, May 1", L"11:11 PM", L"12:48 PM" },
        { L"Tuesday, July 7", L"7:01", L"7:48", true },
    };
    static constexpr struct { CR::Line line; const wchar_t* name; } kLines[] = {
        { CR::kTimeLine, L"time" }, { CR::kDateLine, L"date" }, { CR::kWeatherLine, L"weather" }, { CR::kMediaLine, L"now playing" },   // from the top
    };
    constexpr size_t kTime = 0, kN = std::size(kLines);
    static constexpr const wchar_t* kCorners[] = { L"top-left", L"top-right", L"bottom-left", L"bottom-right" };
    std::wstring bad;
    int n = 0, screens = 0, nBad = 0;
    float worst = 0, worstRow = 0;
    auto fail = [&](const std::wstring& what) { if (++nBad <= 20) bad += L"    FAIL  " + what + L"\r\n"; };
    WeatherReading w;
    w.valid = true; w.code = 3; w.isDay = true; w.temp = 8; w.high = 11; w.low = -3;
    w.fetchedUtc = ToFileTime(now);
    WeatherReading evening = w;
    evening.sunUtc[1] = now + kHour;
    WeatherReading night = w;
    night.code = 0; night.isDay = false;
    ULONGLONG moonAt = now;
    while (MoonPhaseIndex(moonAt, false) != 2) moonAt += 24 * kHour;
    night.fetchedUtc = ToFileTime(moonAt);
    WeatherReading busy = w;
    busy.hasApparent = busy.hasWind = true; busy.apparent = 3; busy.windSpeed = 60; busy.rainChance = 90; busy.rainAtUtc = now;
    const std::wstring track = std::wstring(1, icon::Music) + L" Bonobo \u2014 Kerala";
    float rows[std::size(kCorners)][std::size(kLooks)][kN][2]{};   // each line's top and bottom from the anchor at 500%, DIPs
    for (size_t at = std::size(kScales); at-- > 0;) {              // (from the finest)
        const int scale = kScales[at];
        const UINT dpi = 96 * scale / 100;
        const float k = scale / 100.f;
        for (size_t i = 0; i < std::size(kLooks); ++i) {
            const Look& look = kLooks[i];
            const WeatherReading& sky = look.moon ? night : look.sun ? evening : w;
            const ULONGLONG when = look.moon ? moonAt : now;
            const wchar_t last = look.time[wcslen(look.time) - 1];
            const float in = last == L'0' || last == L'M' ? 0 : kInside, out = in > 0 ? kOutside : 0;   // the time's right end
            Settings s = base;
            s.nowPlaying = true;
            RECT ink[2][kN]{};   // on the left and on the right, px in the bitmap (the same at the top and the bottom)
            FrameLayout top[2];
            for (size_t c = 0; c < std::size(kCorners); ++c) {
                s.position = kCorners[c];
                const size_t side = c % 2;
                const std::wstring name = Fmt(L"%s, %s, %s at %d%%", kCorners[c], look.date, look.time, scale);
                FrameLayout f, g;
                if (!PrepareFitted(r, s, dpi, look.date, look.time, &sky, when, false, f, nullptr, nullptr, track)) { fail(name + L": no layout"); continue; }
                if (c == side) {
                    top[side] = f;
                    for (size_t l = 0; l < kN; ++l) {
                        float off = 0, width = 0;
                        if (!r.LineInkOffset(f, kLines[l].line, off, ~0u, &ink[side][l], &width)) { fail(name + L": no " + kLines[l].name); continue; }
                        const float outer = (off + (side ? width : -width) / 2) * k;   // px from the anchor
                        ++n;
                        const bool loose = l == kTime && side && in > 0;
                        if (!loose && std::fabs(outer) > std::fabs(worst)) worst = outer;
                        if (outer > kTol + (loose ? out * k : 0) || outer < -kTol - (loose ? in * k : 0)) fail(name + Fmt(L": the %s is %+.2f px off the margin", kLines[l].name, outer));
                        if (l > 0 && ink[side][l - 1].bottom >= ink[side][l].top) fail(name + Fmt(L": the %s touches the line above", kLines[l].name));
                    }
                } else if (f.g.width != top[side].g.width || f.g.height != top[side].g.height || f.timeOrigin.x != top[side].timeOrigin.x) {
                    fail(name + L": not laid out as at the top");
                }
                RECT all{ LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN };
                for (size_t l = 0; l < kN; ++l) {
                    const RECT& b = ink[side][l];
                    all = { std::min(all.left, b.left), std::min(all.top, b.top), std::max(all.right, b.right), std::max(all.bottom, b.bottom) };
                    const float edge[2] = { (float)(b.top - f.g.anchorY) / k, (float)(b.bottom - f.g.anchorY) / k };
                    for (int e = 0; e < 2; ++e) {
                        if (at + 1 == std::size(kScales)) { rows[c][i][l][e] = edge[e]; continue; }
                        const float moved = (edge[e] - rows[c][i][l][e]) * k;   // px
                        if (std::fabs(moved) > std::fabs(worstRow)) worstRow = moved;
                        if (std::fabs(moved) > kRows) fail(name + Fmt(L": the %s's %s is %+.1f px off its place", kLines[l].name, e ? L"bottom" : L"top", moved));
                    }
                }
                if (all.left <= 0 || all.top <= 0 || all.right >= f.g.width || all.bottom >= f.g.height) fail(name + L": a line reaches the bitmap's edge");
                // Without the weather, without a track, and at another time.
                for (int v = 0; v < 3; ++v) {
                    if (!PrepareFitted(r, s, dpi, look.date, v == 2 ? look.other : look.time, v == 0 ? nullptr : &sky, when, false, g, nullptr, nullptr,
                                       v == 1 ? std::wstring() : track)) { fail(name + L": no layout"); continue; }
                    const float dx = (g.timeOrigin.x - f.timeOrigin.x) * k - (float)(g.g.anchorX - f.g.anchorX),
                                dy = (g.timeOrigin.y - f.timeOrigin.y) * k - (float)(g.g.anchorY - f.g.anchorY),
                                line = v == 0 ? 0 : (g.weatherOrigin.x - f.weatherOrigin.x) * k - (float)(g.g.anchorX - f.g.anchorX),   // the weather's
                                foot = c < 2 ? 0 : (float)((g.g.lines.bottom - g.g.anchorY) - (f.g.lines.bottom - f.g.anchorY));   // (where the screensaver's drift turns back)
                    if (std::max({ std::fabs(dx), std::fabs(dy), std::fabs(line), std::fabs(foot) }) > 0.01f)
                        fail(name + Fmt(L": %s moves the clock", v == 0 ? L"the weather" : v == 1 ? L"now playing" : L"another time"));
                }
                for (const SIZE& size : kScreens) {
                    if (std::min(size.cx, size.cy) < 600 * k) continue;
                    for (int v = 0; v < 10; ++v) {   // landscape and portrait, the taskbar nowhere or on each side
                        const LONG W = v % 2 ? size.cy : size.cx, H = v % 2 ? size.cx : size.cy, m = std::lround(std::min(W, H) * 0.06), bar = std::lround(48 * k),
                                   icons = std::min(std::lround(80 * k), std::lround(m * 1.575));   // (on the left, from the taskbar)
                        const RECT mon{ -W, 400, 0, 400 + H };
                        RECT work = mon;
                        switch (v / 2) {
                        case 1: work.left += bar; break;
                        case 2: work.top += bar; break;
                        case 3: work.right -= bar; break;
                        case 4: work.bottom -= bar; break;
                        }
                        const POINT pos = app::DesktopPos(mon, work, dpi, s, f.g);
                        const LONG x = side ? std::min(mon.right - m, work.right - m * 3 / 4) : std::max({ mon.left + m, work.left + m * 3 / 4, work.left + icons }),
                                   y = c >= 2 ? std::min(mon.bottom - m, work.bottom - m * 3 / 4) : std::max(mon.top + m, work.top + m * 3 / 4);
                        ++screens;
                        // A clock too wide for its margins (AM/PM on a narrow screen) only has to stay on the screen.
                        const RECT margins = app::CornerInsets(mon, work, dpi);
                        if (all.right - all.left > W - margins.left - margins.right) work = mon;
                        else if (pos.x + f.g.anchorX != x || pos.y + f.g.anchorY != y) fail(name + Fmt(L" on %ldx%ld: not at its margins", W, H));
                        if (pos.x + all.left < work.left || pos.x + all.right > work.right || pos.y + all.top < work.top || pos.y + all.bottom > work.bottom)
                            fail(name + Fmt(L" on %ldx%ld: a line goes over the screen's edge or the taskbar", W, H));
                    }
                }
            }
        }
        for (int v = 0; v < 4; ++v) {   // (the wider one: the same title is cut later, and must still end at the margin)
            const wchar_t* corner = kCorners[v % 2];
            Settings s = base;
            s.position = corner;
            const RECT mon{ 0, 0, std::lround((v < 2 ? 600 : 640) * k), std::lround(960 * k) };
            const std::wstring name = Fmt(L"%s, a busy day on %s screen at %d%%", corner, v < 2 ? L"the narrowest" : L"a narrow", scale);
            FrameLayout f;
            if (!PrepareFitted(r, s, dpi, L"Wednesday, September 30", L"20:08", &busy, now, false, f, nullptr, nullptr,
                               track + std::wstring(80, L'm'), app::CornerRoom(mon, mon, dpi))) { fail(name + L": no layout"); continue; }
            const POINT pos = app::DesktopPos(mon, mon, dpi, s, f.g);
            const LONG m = std::lround(mon.right * 0.06);
            for (const auto& l : kLines) {
                float off = 0, width = 0;
                RECT b{};
                if (!r.LineInkOffset(f, l.line, off, ~0u, &b, &width)) { fail(name + L": no " + l.name); continue; }
                ++n;
                if (pos.x + b.left < m - 2 || pos.x + b.right > mon.right - m + 2) fail(name + Fmt(L": the %s goes over the margin", l.name));
                const float outer = (off + (v % 2 ? width : -width) / 2) * k;
                if (l.line != CR::kTimeLine && std::fabs(outer) > kTol) fail(name + Fmt(L": the %s is %+.2f px off the margin", l.name, outer));
            }
        }
        {
            Settings s = base;
            FrameLayout t, f;
            const std::wstring name = Fmt(L"centre at %d%%", scale);
            const bool laid = PrepareFitted(r, s, dpi, kLooks[0].date, kLooks[0].time, &w, now, false, t, nullptr, nullptr, track);
            s.position = L"centre";
            if (!laid || !PrepareFitted(r, s, dpi, kLooks[0].date, kLooks[0].time, &w, now, false, f, nullptr, nullptr, track)) { fail(name + L": no layout"); continue; }
            if (f.g.width != t.g.width || f.g.height != t.g.height || f.g.anchorY != t.g.anchorY || f.timeOrigin.x != t.timeOrigin.x) fail(name + L": not laid out as at the top");
            // With and without the weather and a track: as much room over the date's capitals as under the last line.
            for (int lines = 0; lines < 4; ++lines) {
                const bool weather = lines & 1, media = lines & 2;
                if (!PrepareFitted(r, s, dpi, kLooks[0].date, kLooks[0].time, weather ? &w : nullptr, now, false, f, nullptr, nullptr, media ? track : L"") ||
                    !f.weather != !weather || !f.media != !media) { fail(name + L": no layout"); continue; }
                const float last = media ? (f.mediaOrigin.y + f.mediaBaseline) * k : weather ? (f.weatherOrigin.y + f.weatherBaseline) * k : (float)f.g.ink.bottom;
                if (lines == 0 && f.g.middleY != f.g.anchorY) fail(name + L": the date and time alone have another middle");
                for (const SIZE& size : kScreens) {
                    const RECT mon{ 0, 0, size.cx, size.cy };
                    const POINT pos = app::DesktopPos(mon, mon, dpi, s, f.g);
                    const float over = (float)pos.y + f.g.ink.top, under = size.cy - (pos.y + last);
                    if (std::abs(2 * (pos.x + f.g.anchorX) - size.cx) > 1 || std::fabs(over - under) > 3)
                        fail(name + Fmt(L" on %ldx%ld%s%s: off the middle, %.0f px over it and %.0f under", size.cx, size.cy, weather ? L", weather" : L"", media ? L", a track" : L"", over, under));
                }
            }
        }
    }
    report += Fmt(L"The other positions: %d lines, on %d screens (sizes x orientation x taskbar x scaling x contents x corners), worst %+.2f px off the "
                  L"margin, %+.1f px off its height%s\r\n", n, screens, worst, worstRow, nBad ? Fmt(L"  UNEXPECTED: %d", nBad).c_str() : L"  OK");
    report += bad;
    return nBad == 0;
}

// The weather line with every combination of extras due (64), long and short readings, and the high and low on and off:
//  - it keeps to WeatherMaxWidth, and to a narrow screen;
//  - it says the same at 9:20 as at 10:20: the hour's digits don't bring extras or take them away;
//  - rain, the last to give way, always shows.
bool CheckFit(ClockRenderer& r, const Settings& base, ULONGLONG now, std::wstring& report) {
    struct Reading { bool fahrenheit; double temp, apparent, high, low, wind; int dir, rain, eu, us; double uv; };
    static constexpr Reading kReadings[] = { { false, 4, -1, 7, 1, 32, 270, 60, 65, 0, 7 }, { false, -12, -21, -9, -18, 105, 315, 100, 120, 0, 11 },
                                             { true, 101, 112, 106, 88, 45, 225, 100, 0, 250, 11 } };
    struct Clock { bool h24, ampm; const wchar_t *early, *late; };
    static constexpr Clock kClocks[] = { { true, false, L"9:20", L"10:20" }, { false, true, L"9:20 PM", L"10:20 PM" } };
    constexpr float kNarrow = 1080 / 1.75f - 48;   // DIPs: a portrait 1080-pixel screen at 175 %
    int n = 0, nBad = 0;
    std::wstring bad;
    for (const Reading& rd : kReadings)
        for (const Clock& c : kClocks)
            for (const bool highLow : { true, false })
                for (unsigned due = 0; due < 64; ++due) {
                    WeatherReading w;
                    w.valid = true; w.fahrenheit = rd.fahrenheit; w.code = 61; w.isDay = true; w.rainChance = -1;
                    w.temp = rd.temp; w.high = rd.high; w.low = rd.low;
                    w.fetchedUtc = ToFileTime(now - 10 * kMin);
                    if (due & kExtraFeels) { w.hasApparent = true; w.apparent = rd.apparent; }
                    if (due & kExtraWind) { w.hasWind = true; w.windSpeed = rd.wind; w.windDir = rd.dir; }
                    if (due & kExtraRain) { w.rainChance = rd.rain; w.rainAtUtc = now - 20 * kMin + 2 * kHour; }
                    if (due & kExtraSun) w.sunUtc[1] = now + 2 * kHour;
                    if (due & kExtraAir) { w.euAqi = rd.eu; w.usAqi = rd.us; }
                    if (due & kExtraUv) w.uvIndex = rd.uv;
                    Settings s = base;
                    s.highLow = highLow; s.hour24 = c.h24; s.showAmPm = c.ampm; s.leadingZero = false;
                    std::wstring first;
                    struct Try { const wchar_t* time; float room; };
                    for (const Try& t : { Try{ c.early, 0 }, Try{ c.late, 0 }, Try{ c.early, kNarrow } }) {
                        FrameLayout f;
                        std::wstring line;
                        unsigned dropped = 0;
                        const wchar_t* what = nullptr;
                        if (!PrepareFitted(r, s, 96, L" ", t.time, &w, now, rd.fahrenheit, f, &line, &dropped, L"", t.room)) what = L"no layout";
                        const float budget = f.hhmmWidth * (float)(s.weatherMaxWidth / 100.0);
                        if (what) {}
                        else if (f.weatherWidth > (t.room > 0 ? std::min(budget, t.room) : budget) + 0.01f) what = L"too wide";
                        else if (dropped & kExtraRain) what = L"rain left out";
                        else if (first.empty()) first = line;
                        else if (t.room == 0 && line != first) what = L"another line at the next hour";
                        ++n;
                        if (what && ++nBad <= 10) bad += Fmt(L"    UNEXPECTED %s, %s, extras %u: \"%s\"\r\n", what, t.time, due, Visible(line).c_str());
                    }
                }
    report += Fmt(L"Weather line, every combination of extras: %d lines%s\r\n", n, nBad ? Fmt(L"  UNEXPECTED: %d", nBad).c_str() : L"  OK");
    report += bad;
    return nBad == 0;
}

}  // namespace

int RunWeatherTest(const std::wstring& outDirArg) {
    std::wstring dir = outDirArg.empty() ? DataDir() : outDirArg;
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
    CreateDirectoryW(dir.c_str(), nullptr);   // no-op if it exists

    ClockRenderer r;
    if (!r.Init()) { Log(L"weather-test: renderer init failed"); return 1; }

    // Synthetic "now": today 14:20 local, so hour-rounded rain times and sun offsets are easy to read.
    SYSTEMTIME lt{}; GetLocalTime(&lt);
    lt.wHour = 14; lt.wMinute = 20; lt.wSecond = 0; lt.wMilliseconds = 0;
    SYSTEMTIME ut{}; FILETIME ft{};
    ULONGLONG synthNow = NowUtc();
    if (TzSpecificLocalTimeToSystemTime(nullptr, &lt, &ut) && SystemTimeToFileTime(&ut, &ft)) synthNow = ToTicks(ft);

    Builder b;
    b.now = synthNow;
    BuildSynthetic(b);
    const int madeUp = (int)b.cases.size();
    BuildReal(b, NowUtc());

    // Format every line once; the text doesn't depend on the DPI.
    std::wstring report = L"Weather line self-test\r\n";
    report += Fmt(L"Synthetic cases: now = %s (PC local), readings fetched 10 min earlier unless stated.\r\n", LocalStr(synthNow).c_str());
    report += Fmt(L"Real cities: fetched live at %s (PC local).\r\n\r\n", LocalStr(NowUtc()).c_str());
    int n = 0;
    bool linesOk = true;
    for (Case& c : b.cases) {
        ++n;
        std::wstring status;
        if (c.error.empty()) {
            c.line = FormatWeatherLine(c.w, c.now, c.s, c.fahrenheit);
            // What the clock would show (widths are in DIPs, so any DPI gives the same answer).
            FrameLayout f;
            if (!c.line.empty() && r.Prepare(c.s, 120, L" ", L"14:20", c.line, f) && f.timeRefWidth > 0)
                c.fullRatio = 100.f * f.weatherWidth / f.timeRefWidth;
            PrepareFitted(r, c.s, 120, L" ", L"14:20", &c.w, c.now, c.fahrenheit, f, &c.fitted, &c.dropped, c.media);
            if (f.weather && f.timeRefWidth > 0) c.fittedRatio = 100.f * f.weatherWidth / f.timeRefWidth;
            if (c.expectEmpty) status = c.line.empty() ? L" (empty, as expected)" : L" UNEXPECTED: " + Visible(c.line);
            else if (c.line.empty()) status = L" UNEXPECTED: empty line";
            if (n <= madeUp && c.line.empty() != c.expectEmpty) linesOk = false;   // (what the weather service says today doesn't fail it)
        }
        c.label += status;
        report += Fmt(L"%02d. %s\r\n", n, c.label.c_str());
        report += c.error.empty() ? Fmt(L"    line: \"%s\"  (%.0f%% of the time's width)\r\n", Visible(c.line).c_str(), c.fullRatio)
                                  : std::wstring(L"    (no line: fetch failed)\r\n");
        if (c.dropped) {
            std::wstring what;
            if (c.dropped & kExtraSun) what += L" sun";
            if (c.dropped & kExtraWind) what += L" wind";
            if (c.dropped & kExtraUv) what += L" UV";
            if (c.dropped & kExtraAir) what += L" air";
            if (c.dropped & kExtraFeels) what += L" feels";
            if (c.dropped & kExtraRain) what += L" rain";
            report += Fmt(L"    shown: \"%s\"  (%.0f%%; left out:%s)\r\n", Visible(c.fitted).c_str(), c.fittedRatio, what.c_str());
        }
        if (!c.media.empty()) report += L"    media: \"" + Visible(c.media) + L"\"\r\n";
        report += c.detail;
        report += L"\r\n";
    }
    report += L"Weather replies, good and broken:\r\n";
    const bool repliesOk = WeatherCheckReplies(report);
    report += L"\r\n";
    report += L"Weather effects by setting and weather:\r\n";
    const bool effectsOk = CheckEffects(report);
    report += L"\r\nReadable lines on any wallpaper (AdaptiveLegibility):\r\n";
    const bool legibleOk = CheckLegibility(report) && CheckShadow(r, report);
    report += L"\r\nLines that roll (TransitionStyle=roll):\r\n";
    const bool rollOk = CheckRoll(r, report);
    report += L"\r\nPainted skies:\r\n";
    const bool skyOk = CheckSky(report);
    report += L"\r\n";
    const bool fitOk = CheckFit(r, b.Defaults(), synthNow, report);
    report += L"\r\n";
    report += L"Track titles on the now-playing line (CleanTrackTitle):\r\n";
    for (const wchar_t* t : { L"Flower In A Hurricane (feat. Tame Impala, SZA, King Gizzard & the Lizard Wizard) [From GTAVI: Original Score]",
                              L"Die With A Smile (with Bruno Mars)", L"Bohemian Rhapsody - Remastered 2011",
                              L"Here Comes The Sun (2019 Mix) [Remastered]", L"Shape of You (Acoustic)",
                              L"Levitating (feat. DaBaby) (Remix)", L"Time (Live)", L"(Sittin' On) The Dock of the Bay",
                              L"Lights (feat. Guest (Remix))", L"Lights (Live (feat. Guest))",
                              L"[feat. Only]" })
        report += L"    \"" + std::wstring(t) + L"\"  ->  \"" + CleanTrackTitle(t) + L"\"\r\n";
    bool titlesOk = true;
    static const struct { const wchar_t *title, *want; } kTitles[] = {
        { L"One (feat. A)", L"One" }, { L"One (Feat A)", L"One" }, { L"One [ft. A]", L"One" }, { L"One (ft A)", L"One" }, { L"One (featuring A)", L"One" },
        { L"One (prod. A)", L"One" }, { L"One (prod by A)", L"One" }, { L"One (Produced by A)", L"One" }, { L"One (with A)", L"One" },
        { L"One [From B]", L"One" }, { L"One (2011 Remaster)", L"One" }, { L"One (Live (feat. A))", L"One (Live)" },
        { L"One (Prodigy Remix)", L"One (Prodigy Remix)" }, { L"One (Feathers)", L"One (Feathers)" }, { L"One (Production Mix)", L"One (Production Mix)" },
        { L"One [Without You]", L"One [Without You]" }, { L"(feat. A)", L"(feat. A)" },
    };
    for (const auto& t : kTitles)
        if (const std::wstring got = CleanTrackTitle(t.title); got != t.want) {
            titlesOk = false;
            report += L"FAIL  \"" + std::wstring(t.title) + L"\" gives \"" + got + L"\"\r\n";
        }
    if (titlesOk) report += L"PASS  credits go, names and versions that only start like one stay\r\n";
    report += L"What the now-playing line says (NowPlayingText):\r\n";
    for (const wchar_t* show : { L"title-artist", L"artist-title", L"title", L"artist", L"" })
        report += L"    \"" + std::wstring(show) + L"\"  ->  \"" + TrackLine(L"Low Tide", L"Field Notes", show) + L"\"\r\n";
    // A web page can set any title.
    const std::wstring smiley = L"\xD83D\xDE00";   // one character, two halves
    std::wstring smileys = L"a";
    for (int i = 0; i < 150; ++i) smileys += smiley;
    const std::wstring cut = TrackText(smileys);
    const bool trackOk = TrackText(L"So What") == L"So What" && TrackText(L" one\r\n\ttwo\x2028three\x85 ") == L"one two three" &&
                         TrackText(std::wstring(5000, L'\n')).empty() && TrackText(std::wstring(1, (wchar_t)0xE001) + L"x") == L"x" &&
                         TrackText(std::wstring(200, L'x')) == std::wstring(200, L'x') &&
                         TrackText(std::wstring(100000, L'x')) == std::wstring(200, L'x') + L"\u2026" &&
                         cut == smileys.substr(0, 199) + L"\u2026";
    report += trackOk ? L"PASS  one line, no control characters, at most 200 characters (TrackText)\r\n"
                      : L"FAIL  one line, no control characters, at most 200 characters (TrackText)\r\n";
    report += L"\r\n";
    {
        const std::string u8 = "\xEF\xBB\xBF" + Utf8(report);
        HANDLE h = CreateFileW((dir + L"weather-test.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            DWORD wr = 0;
            WriteFile(h, u8.data(), (DWORD)u8.size(), &wr, nullptr);
            CloseHandle(h);
        } else {
            Log(L"weather-test: cannot write the report (error %lu)", GetLastError());
        }
    }

    // Render the galleries at the user's two monitor DPIs.
    int rc = linesOk && repliesOk && effectsOk && skyOk && legibleOk && rollOk && fitOk && titlesOk && trackOk ? 0 : 1;
    for (UINT dpi : { 120u, 192u }) {
        std::vector<GalleryRow> rows;
        for (const Case& c : b.cases) {
            GalleryRow row;
            row.label = c.label;
            if (c.error.empty() && !c.fitted.empty()) {
                // Date/time aren't drawn (drawDate=false, timeMask=0); a space keeps their layouts valid.
                // The row shows what the clock would show (the fitted line).
                FrameLayout f;
                // The time's text only sets the width budget (it isn't drawn).
                if (r.Prepare(c.s, dpi, L" ", L"14:20", c.fitted, f, c.media) && f.weather) {
                    f.mediaAlpha = c.mediaAlpha;
                    row.bmp = r.RenderFrame(f, RGB(255, 255, 255), false, false, 0, true);
                    row.srcTop = std::max(0.f, f.weatherOrigin.y * dpi / 96.f - 6.f);
                }
                if (!row.bmp) { row.label += L" (RENDER FAILED)"; rc = 1; }
            }
            rows.push_back(std::move(row));
        }
        const std::wstring path = dir + Fmt(L"weather-test-%u.png", dpi);
        if (!r.SaveGallery(path, rows, (float)dpi)) { Log(L"weather-test: could not save %s", path.c_str()); rc = 1; }
    }

    // Worst case, drawn as the whole clock: a long date, every weather extra due at once and a
    // long track title, at the default width limit, at 180% and with no limit.
    {
        WeatherReading w = b.Base();
        w.code = 95; w.temp = -4; w.high = 7; w.low = -11;
        w.hasApparent = true; w.apparent = -12;
        w.hasWind = true; w.windSpeed = 65; w.windDir = 315;
        w.rainChance = 90; w.rainAtUtc = synthNow - 20 * kMin + kHour;
        w.uvIndex = 11; w.euAqi = 85;
        w.sunUtc[0] = synthNow - 8 * kHour; w.sunUtc[1] = synthNow + kHour;
        w.sunUtc[2] = synthNow + 16 * kHour; w.sunUtc[3] = synthNow + 26 * kHour;
        const std::wstring media = std::wstring(1, icon::Music) +
            L" Godspeed You! Black Emperor — Storm: Lift Yr. Skinny Fists Like Antennas to Heaven";
        const std::wstring date = L"Wednesday, September 30", time = L"20:08";
        for (UINT dpi : { 120u, 192u }) {
            std::vector<GalleryRow> rows;
            for (double mw : { 150.0, 180.0, 1000.0 }) {
                Settings s = b.Defaults();
                s.weatherMaxWidth = mw;
                FrameLayout f;
                std::wstring line;
                unsigned dropped = 0;
                GalleryRow row;
                row.label = mw >= 1000 ? std::wstring(L"Worst case, no width limit") : Fmt(L"Worst case, WeatherMaxWidth=%.0f", mw);
                if (PrepareFitted(r, s, dpi, date, time, &w, synthNow, false, f, &line, &dropped, media))
                    row.bmp = r.RenderFrame(f, RGB(255, 255, 255), false);
                if (!row.bmp) { row.label += L" (RENDER FAILED)"; rc = 1; }
                rows.push_back(std::move(row));
            }
            const std::wstring path = dir + Fmt(L"worst-case-%u.png", dpi);
            if (!r.SaveGallery(path, rows, (float)dpi)) { Log(L"weather-test: could not save %s", path.c_str()); rc = 1; }
        }
    }

    // Centring: every line's ink, as drawn in the frame (icons included), against the centre
    // line, at both monitor DPIs, in physical pixels. Lines start on whole pixels (so a minute's
    // unchanged digits land on the same pixels), which alone allows half a pixel, and edges are
    // estimated to a fraction of a pixel. More than kTol px off is UNEXPECTED.
    {
        constexpr float kTol = 0.6f;   // px
        struct Check { std::wstring what; int n = 0, bad = 0; float worst = 0; std::wstring worstAt, badList, note; };
        std::vector<Check> checks;
        UINT dpiNow = 96;
        auto record = [&](Check& c, const std::wstring& at, float offDip) {
            const float off = offDip * dpiNow / 96.f;
            ++c.n;
            if (std::fabs(off) >= std::fabs(c.worst)) { c.worst = off; c.worstAt = at; }
            if (std::fabs(off) > kTol && ++c.bad <= 12) c.badList += Fmt(L" %s %+.2f", at.c_str(), off);
        };
        // Same text as the clock's FormatTime (main.cpp).
        auto timeText = [](int h, int m, const Settings& s) {
            const wchar_t* suffix = L"";
            if (!s.hour24) { suffix = h < 12 ? L" AM" : L" PM"; h %= 12; if (h == 0) h = 12; }
            return Fmt(s.leadingZero ? L"%02d:%02d%s" : L"%d:%02d%s", h, m, (!s.hour24 && s.showAmPm) ? suffix : L"");
        };
        struct TimeFormat { const wchar_t* name; bool h24, lz, ampm; };
        const TimeFormat formats[] = { { L"24-hour 07:05", true, true, false }, { L"24-hour 7:05", true, false, false },
                                       { L"12-hour 7:05 PM", false, false, true } };
        for (UINT dpi : { 120u, 192u }) {
            dpiNow = dpi;
            for (const auto& tf : formats) {
                // The colon keeps its place at the middle of the digits' height, the digits before it move only with
                // the hour, and the two ends of the time stay about as far from the centre line.
                Check c; c.what = Fmt(L"Time, %s, every minute, %u DPI", tf.name, dpi);
                Settings s = b.Defaults();
                s.hour24 = tf.h24; s.leadingZero = tf.lz; s.showAmPm = tf.ampm;
                float lean = 0, moved = 0, was = 0, low = 0; std::wstring leanAt;
                for (int m = 0; m < 24 * 60; ++m) {
                    const std::wstring t = timeText(m / 60, m % 60, s);
                    FrameLayout f;
                    float off = 0;
                    RECT colon{}, digit{};
                    if (!r.Prepare(s, dpi, L" ", t, L"", f) || f.colonIndex < 0) { rc = 1; continue; }
                    r.CentreLines(f);
                    if (r.LineInkOffset(f, ClockRenderer::kTimeLine, off, 1u << f.colonIndex, &colon)) record(c, t, off - f.colonAt);
                    else rc = 1;
                    if (tf.h24 && tf.lz && f.colonAt != 0) { ++c.bad; c.badList += L" " + t + L" (not in the middle)"; }
                    const float x = r.TimeCharX(f, 0) - f.g.anchorX;
                    if (m % 60) moved = std::max(moved, std::fabs(x - was));
                    was = x;
                    if (!r.LineInkOffset(f, ClockRenderer::kTimeLine, off)) { rc = 1; continue; }
                    if (std::fabs(off) > std::fabs(lean)) { lean = off; leanAt = t; }
                    if (m % 60 == 0) {   // the same at every minute, so the hours are enough
                        if (!r.LineInkOffset(f, ClockRenderer::kTimeLine, off, 1u, &digit)) { rc = 1; continue; }
                        const float d = ((colon.top + colon.bottom) - (digit.top + digit.bottom)) / 2.f;
                        if (std::fabs(d) > std::fabs(low)) low = d;
                    }
                }
                const float size = (float)s.timeSize * dpi / 96.f;
                c.note = Fmt(L"; within an hour the hour moves by %.2f px; the whole time leans up to %+.1f px (%s); the colon is up to %+.1f px "
                             L"from the middle of the digits' height", moved, lean * dpi / 96.f, leanAt.c_str(), low);
                if (moved > 0.1f) { ++c.bad; c.badList += L" (the hour moves)"; }
                if (std::fabs(lean) > 0.045f * (float)s.timeSize) { ++c.bad; c.badList += L" (the time leans)"; }
                if (std::fabs(low) > 0.02f * size) { ++c.bad; c.badList += L" (the colon is not at the digits' middle)"; }
                checks.push_back(std::move(c));
            }
            {   // Every date of a year, as the default DateFormat writes it.
                Check c; c.what = Fmt(L"Date, every day of 2027, %u DPI", dpi);
                const Settings s = b.Defaults();
                SYSTEMTIME st{}; st.wYear = 2027; st.wMonth = 1; st.wDay = 1;
                FILETIME jan1{};
                SystemTimeToFileTime(&st, &jan1);
                for (int d = 0; d < 365; ++d) {
                    const ULONGLONG t = ToTicks(jan1) + (ULONGLONG)d * 24ULL * kHour;
                    SYSTEMTIME day{};
                    const FILETIME dft = ToFileTime(t);
                    FileTimeToSystemTime(&dft, &day);
                    wchar_t buf[96] = {};
                    GetDateFormatEx(s.dateLocale.c_str(), 0, &day, s.dateFormat.c_str(), buf, 96, nullptr);
                    FrameLayout f;
                    float off = 0;
                    if (PrepareFitted(r, s, dpi, buf, L"14:20", nullptr, synthNow, false, f, nullptr, nullptr, L"") &&
                        r.LineInkOffset(f, ClockRenderer::kDateLine, off)) record(c, buf, off);
                    else rc = 1;
                }
                checks.push_back(std::move(c));
            }
            {   // Every weather and now-playing line of the cases above.
                Check cw, cm;
                cw.what = Fmt(L"Weather line, every case, %u DPI", dpi);
                cm.what = Fmt(L"Now-playing line, every case, %u DPI", dpi);
                int idx = 0;
                for (const Case& c : b.cases) {
                    ++idx;
                    if (!c.error.empty() || c.fitted.empty()) continue;
                    FrameLayout f;
                    float off = 0;
                    if (!PrepareFitted(r, c.s, dpi, L" ", L"14:20", &c.w, c.now, c.fahrenheit, f, nullptr, nullptr, c.media)) { rc = 1; continue; }
                    if (f.weather && r.LineInkOffset(f, ClockRenderer::kWeatherLine, off)) record(cw, Fmt(L"#%02d", idx), off);
                    if (f.media && r.LineInkOffset(f, ClockRenderer::kMediaLine, off)) record(cm, Fmt(L"#%02d", idx), off);
                }
                checks.push_back(std::move(cw));
                checks.push_back(std::move(cm));
            }
        }
        std::wstring placed;
        if (!CheckAlignment(r, b.Defaults(), synthNow, placed)) rc = 1;
        if (!CheckPlaces(r, b.Defaults(), synthNow, placed)) rc = 1;
        std::wstring rep = Fmt(L"Centring self-test: each line's ink box against the centre line, in physical pixels (+ = right).\r\n"
                               L"120 DPI = 125%% scaling, 192 DPI = 200%%. Over %.1f px = UNEXPECTED.\r\n\r\n", kTol) + placed;
        for (const Check& c : checks) {
            rep += Fmt(L"%s: %d checked, worst %+.2f (%s)%s", c.what.c_str(), c.n, c.worst, c.worstAt.c_str(), c.note.c_str());
            rep += c.bad ? Fmt(L"  UNEXPECTED: %d over %.1f:%s\r\n", c.bad, kTol, c.badList.c_str()) : std::wstring(L"  OK\r\n");
            if (c.bad) rc = 1;
        }

        // A sheet of hard times, with the centre line drawn.
        for (UINT dpi : { 120u, 192u }) {
            std::vector<GalleryRow> sheet;
            for (const wchar_t* t : { L"04:11", L"10:41", L"11:11", L"11:44", L"13:23", L"17:38", L"20:08", L"21:47", L"7:05", L"1:11 PM" }) {
                FrameLayout f;
                GalleryRow row;
                row.label = t;
                if (PrepareFitted(r, b.Defaults(), dpi, L"Sunday, November 22", t, nullptr, synthNow, false, f, nullptr, nullptr, L"")) {
                    f.guide = true;
                    row.bmp = r.RenderFrame(f, RGB(255, 255, 255), false);
                }
                if (!row.bmp) { row.label += L" (RENDER FAILED)"; rc = 1; }
                sheet.push_back(std::move(row));
            }
            const std::wstring path = dir + Fmt(L"time-centring-%u.png", dpi);
            if (!r.SaveGallery(path, sheet, (float)dpi)) rc = 1;
        }
        const std::string u8 = "\xEF\xBB\xBF" + Utf8(rep);
        HANDLE h = CreateFileW((dir + L"centring.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) { DWORD wr = 0; WriteFile(h, u8.data(), (DWORD)u8.size(), &wr, nullptr); CloseHandle(h); }
    }
    return rc;
}
