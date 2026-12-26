#include "weatherline.h"
#include "render.h"   // kSunriseIcon / kSunsetIcon
#include "icons.h"
#include <algorithm>
#include <cmath>
#include <cwctype>

namespace {

constexpr ULONGLONG kTicksPerSecond = 10000000ULL;
constexpr ULONGLONG kTicksPerHour = 3600ULL * kTicksPerSecond;
constexpr ULONGLONG kTicksPerDay = 24ULL * kTicksPerHour;

// WMO weather interpretation code -> one of the app's icons (icons.h). moon: the icon for a
// clear night (the current phase).
wchar_t WeatherIcon(int code, bool day, wchar_t moon) {
    switch (code) {
    case 0:  return day ? icon::Clear : moon;
    case 1:  return day ? icon::MainlyClear : icon::MainlyClearNight;
    case 2:  return day ? icon::PartlyCloudy : icon::PartlyCloudyNight;
    case 3:  return icon::Overcast;
    case 45: case 48: return icon::Fog;
    case 51: case 53: case 55: case 56: case 57: return icon::Drizzle;
    case 61: case 63: case 65: case 66: case 67: return icon::Rain;
    case 80: case 81: case 82: return day ? icon::Showers : icon::ShowersNight;
    case 71: case 73: case 75: case 77: case 85: case 86: return icon::Snow;
    case 95: case 96: case 99: return icon::Thunder;
    default: return icon::Overcast;
    }
}

std::wstring Degrees(double v) {
    const long r = lround(v);
    wchar_t b[16];
    swprintf_s(b, r < 0 ? L"−%ld°" : L"%ld°", r < 0 ? -r : r);   // typographic minus
    return b;
}

// Minutes after local midnight (the PC's time zone) of a UTC instant, or -1.
int LocalMinutes(ULONGLONG utc) {
    const FILETIME ft{ (DWORD)utc, (DWORD)(utc >> 32) };
    SYSTEMTIME su, sl;
    if (!FileTimeToSystemTime(&ft, &su) || !SystemTimeToTzSpecificLocalTime(nullptr, &su, &sl)) return -1;
    return sl.wHour * 60 + sl.wMinute;
}

std::wstring ClockText(int minutes, const Settings& s) {   // "07:38" / "7:38 AM", like the clock
    const int h = minutes / 60 % 24, m = minutes % 60;
    wchar_t b[24];
    if (s.hour24) swprintf_s(b, s.leadingZero ? L"%02d:%02d" : L"%d:%02d", h, m);
    else          swprintf_s(b, L"%d:%02d %s", (h + 11) % 12 + 1, m, h < 12 ? L"AM" : L"PM");
    return b;
}

// The hour of a rain slot, which starts on the hour: "15:00", or just "3 PM" in the 12-hour format.
std::wstring HourText(int minutes, const Settings& s) {
    std::wstring t = ClockText(minutes, s);
    if (!s.hour24)
        if (const size_t at = t.find(L":00"); at != std::wstring::npos) t.erase(at, 3);
    return t;
}

// The first sunrise/sunset after nowUtc. A cached reading can be days old: its times are moved
// on by whole days until one lies ahead (sun times drift only a few minutes a day).
bool NextSunEvent(const WeatherReading& w, ULONGLONG nowUtc, ULONGLONG& at, bool& sunrise) {
    for (ULONGLONG days = 0; days < 8; ++days) {
        bool found = false;
        for (int e = 0; e < 4; ++e) {
            if (!w.sunUtc[e]) continue;
            const ULONGLONG t = w.sunUtc[e] + days * kTicksPerDay;
            if (t > nowUtc && (!found || t < at)) { found = true; at = t; sunrise = (e % 2) == 0; }
        }
        if (found) return true;
    }
    return false;   // no sun times (polar day/night, or an old cache)
}

}  // namespace

ULONGLONG NowUtc() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (ULONGLONG(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

bool SunNight(const WeatherReading& w, ULONGLONG nowUtc, bool& night) {
    ULONGLONG at = 0;
    bool sunrise = false;
    if (!w.valid || !NextSunEvent(w, nowUtc, at, sunrise)) return false;
    night = sunrise;
    return true;
}

bool DayAt(const WeatherReading& w, ULONGLONG nowUtc) {
    bool night = false;
    return SunNight(w, nowUtc, night) ? !night : w.isDay;
}

std::wstring FormatWeatherLine(const WeatherReading& w, ULONGLONG nowUtc, const Settings& s, bool fahrenheit,
                               unsigned omit, unsigned* shown) {
    if (shown) *shown = 0;
    auto use = [&](unsigned extra) {   // an extra that is due: show it unless it is to be left out
        if (omit & extra) return false;
        if (shown) *shown |= extra;
        return true;
    };
    if (!w.valid || !s.showWeather) return L"";
    if (w.fahrenheit != fahrenheit) return L"";   // units just changed: wait for the new reading
    const ULONGLONG thenU = (ULONGLONG(w.fetchedUtc.dwHighDateTime) << 32) | w.fetchedUtc.dwLowDateTime;
    // (A reading "from the future" means the PC clock was set back: keep showing it.)
    if (nowUtc > thenU && (nowUtc - thenU) / kTicksPerSecond > kWeatherStaleSeconds) return L"";

    const wchar_t* en = L"\u2002";   // en space (escaped: an invisible character is easily lost in editing)
    const wchar_t* em = L"\u2002\u2004";   // between groups: en + a third (~0.8 em; a full em left holes)
    const wchar_t moon = (wchar_t)(icon::MoonPhase0 + (w.moon >= 0 ? MoonSeen(w.moon, w.latitude < 0) : MoonPhaseIndex(nowUtc, w.latitude < 0)));
    std::wstring line = std::wstring(1, WeatherIcon(w.code, DayAt(w, nowUtc), moon)) + kIconGap + Degrees(w.temp);
    if (s.feelsLike && w.hasApparent && std::fabs(w.apparent - w.temp) >= s.feelsLikeDiff &&
        lround(w.apparent) != lround(w.temp) && use(kExtraFeels))
        line += std::wstring(em) + L"feels " + Degrees(w.apparent);
    const std::wstring highLow = s.highLow ? L"↑" + Degrees(w.high) + en + L"↓" + Degrees(w.low) : std::wstring();   // ↑ high  ↓ low
    const bool corner = PlaceOf(s).corner;   // there it is a line of its own
    if (!corner && s.highLow) line += em + highLow;
    if (s.wind && w.hasWind && w.windSpeed >= s.windThreshold && use(kExtraWind)) {
        static const wchar_t* kCompass[] = { L"N", L"NE", L"E", L"SE", L"S", L"SW", L"W", L"NW" };
        wchar_t b[48];
        swprintf_s(b, L"%ld %s %s", lround(w.windSpeed), w.fahrenheit ? L"mph" : L"km/h",
                   kCompass[((w.windDir % 360 + 360) % 360 * 2 + 45) / 90 % 8]);   // the direction it blows from
        line += std::wstring(em) + icon::Wind + kIconGap + b;
    }
    // Rain: the hour slot with the highest chance within RainHours. "now" while that slot runs;
    // a slot that has already ended (the reading is up to 30 min old) is dropped.
    if (w.rainChance >= 0 && w.rainChance >= s.rainThreshold && w.rainAtUtc &&
        w.rainAtUtc + kTicksPerHour > nowUtc &&
        w.rainAtUtc < nowUtc + (ULONGLONG)(s.rainHours * (double)kTicksPerHour) && use(kExtraRain)) {
        wchar_t b[48];
        const int at = w.rainAtUtc <= nowUtc ? 0 : LocalMinutes(w.rainAtUtc);
        if (w.rainAtUtc <= nowUtc) swprintf_s(b, L"%d%% now", w.rainChance);
        else if (at >= 0)          swprintf_s(b, L"%d%% at %s", w.rainChance, HourText(at, s).c_str());
        else                       swprintf_s(b, L"%d%%", w.rainChance);   // (the time couldn't be converted)
        line += std::wstring(em) + icon::Umbrella + kIconGap + b;
    }
    // Air quality from "poor": European index, or the US index with Fahrenheit.
    if (s.airQuality) {
        const wchar_t* air = nullptr;
        if (!fahrenheit && w.euAqi >= 60)
            air = w.euAqi >= 100 ? L"Air extremely poor" : w.euAqi >= 80 ? L"Air very poor" : L"Air poor";
        if (fahrenheit && w.usAqi >= 101)
            air = w.usAqi >= 301 ? L"Air hazardous" : w.usAqi >= 201 ? L"Air very unhealthy"
                : w.usAqi >= 151 ? L"Air unhealthy" : L"Air poor";
        if (air && use(kExtraAir)) line += std::wstring(em) + air;
    }
    if (s.uv && w.uvIndex >= 0 && w.uvIndex >= s.uvThreshold && lround(w.uvIndex) > 0 && use(kExtraUv)) {
        wchar_t b[16];
        swprintf_s(b, L"UV %ld", lround(w.uvIndex));
        line += std::wstring(em) + b;
    }
    ULONGLONG at = 0;
    bool sunrise = false;
    if (s.sunTimes && NextSunEvent(w, nowUtc, at, sunrise) &&
        (s.sunHours <= 0 || at - nowUtc <= (ULONGLONG)(s.sunHours * (double)kTicksPerHour)) && LocalMinutes(at) >= 0 &&
        use(kExtraSun))
        line += std::wstring(em) + (sunrise ? kSunriseIcon : kSunsetIcon) + kIconGap + ClockText(LocalMinutes(at), s);
    if (corner && s.highLow) line += L"\n" + highLow;
    return line;
}

WeatherReading MadeUpReading(ULONGLONG nowUtc, const Settings& s, bool fahrenheit, int code, bool day) {
    WeatherReading w;
    w.valid = true;
    w.fahrenheit = fahrenheit;
    w.fetchedUtc = { (DWORD)nowUtc, (DWORD)(nowUtc >> 32) };
    w.code = code;
    w.isDay = day;
    w.temp = -12; w.high = -8; w.low = -21;
    w.hasApparent = true;
    w.apparent = w.temp - std::max(7.0, s.feelsLikeDiff);
    w.hasWind = true;
    w.windSpeed = std::max(48.0, s.windThreshold);
    w.windDir = 315;
    w.rainChance = 100;
    w.uvIndex = std::max(11.0, s.uvThreshold);
    w.euAqi = 100;   // the longest names
    w.usAqi = 201;
    // On the hour and the quarter, not so long from now: the line stays the same from one minute to the next.
    constexpr ULONGLONG kQuarter = kTicksPerHour / 4;
    w.rainAtUtc = (nowUtc / kTicksPerHour + 1) * kTicksPerHour;
    w.sunUtc[day ? 1 : 0] = (nowUtc / kQuarter + 1) * kQuarter;
    return w;
}

bool PrepareFitted(ClockRenderer& r, const Settings& s, UINT dpi, const std::wstring& date, const std::wstring& time,
                   const WeatherReading* w, ULONGLONG nowUtc, bool fahrenheit, FrameLayout& f,
                   std::wstring* line, unsigned* dropped, const std::wstring& media, float room) {
    static const unsigned kDropOrder[] = { kExtraSun, kExtraWind, kExtraUv, kExtraAir, kExtraFeels, kExtraRain };   // least important first
    unsigned omit = 0, shown = 0;
    std::wstring text = w ? FormatWeatherLine(*w, nowUtc, s, fahrenheit, omit, &shown) : std::wstring();
    if (!r.Prepare(s, dpi, date, time, text, f, media, room)) return false;
    for (unsigned extra : kDropOrder) {
        if (!f.weather || f.weatherWidth <= f.weatherBudget) break;
        if (!(shown & extra)) continue;
        omit |= extra;
        text = FormatWeatherLine(*w, nowUtc, s, fahrenheit, omit, &shown);
        if (!r.Prepare(s, dpi, date, time, text, f, media, room)) return false;
    }
    r.CentreLines(f);
    if (line) {
        *line = text;
        std::replace(line->begin(), line->end(), L'\n', L'\u2002');   // (an en space, as between groups)
    }
    if (dropped) *dropped = omit;
    return true;
}

double MoonPhase(ULONGLONG nowUtc, bool southern) {
    // Days since a known new moon (2000-01-06 18:14 UTC), modulo the mean synodic month.
    constexpr double kSynodic = 29.530588853;
    constexpr ULONGLONG kNewMoon2000 = 125916560400000000ULL;   // 2000-01-06 18:14 UTC as FILETIME ticks
    const double days = ((double)nowUtc - (double)kNewMoon2000) / (double)kTicksPerDay;
    double age = std::fmod(days, kSynodic);
    if (age < 0) age += kSynodic;
    return southern ? 1 - age / kSynodic : age / kSynodic;   // seen from the south, the lit side is mirrored
}

int MoonPhaseIndex(ULONGLONG nowUtc, bool southern) {
    return MoonSeen((int)std::floor(MoonPhase(nowUtc, false) * 8.0 + 0.5) % 8, southern);
}

int MoonSeen(int phase, bool southern) { return southern ? (8 - phase) % 8 : phase; }

std::wstring TrackText(const std::wstring& raw) {
    constexpr size_t kMax = 200;
    std::wstring t;
    for (wchar_t ch : raw) {
        if (ch >= 0xE000 && ch <= 0xF8FF) continue;   // private use: would be taken for an icon
        if (ch < 0x20 || (ch >= 0x7F && ch < 0xA0) || ch == 0x2028 || ch == 0x2029) ch = L' ';
        if (ch == L' ' && (t.empty() || t.back() == L' ')) continue;
        if (t.size() == kMax) {
            if (t.back() >= 0xD800 && t.back() < 0xDC00) t.pop_back();   // not half a character
            while (!t.empty() && t.back() == L' ') t.pop_back();
            return t + L"\u2026";
        }
        t += ch;
    }
    if (!t.empty() && t.back() == L' ') t.pop_back();
    return t;
}

std::wstring CleanTrackTitle(const std::wstring& title) {
    auto lower = [](std::wstring s) { for (auto& ch : s) ch = (wchar_t)towlower(ch); return s; };
    auto crowds = [&](const std::wstring& inside) {   // content of a bracketed group
        // Whole words only: "(Prodigy Remix)", "(Feathers)" and "(Production Mix)" belong to the title.
        static const wchar_t* kStarts[] = { L"feat", L"ft", L"featuring", L"with ", L"prod", L"produced by", L"from " };
        std::wstring s = lower(inside);
        while (!s.empty() && iswspace(s.front())) s.erase(s.begin());
        for (const wchar_t* k : kStarts) {
            const size_t n = wcslen(k);
            if (s.rfind(k, 0) == 0 && (k[n - 1] == L' ' || n == s.size() || !iswalnum(s[n]))) return true;
        }
        return s.find(L"remaster") != std::wstring::npos;
    };
    std::wstring t = title;
    for (size_t from = 0;;) {
        const size_t open = t.find_first_of(L"([", from);
        if (open == std::wstring::npos) break;
        const wchar_t oc = t[open], cc = oc == L'(' ? L')' : L']';
        size_t close = std::wstring::npos;
        for (size_t k = open + 1, depth = 1; k < t.size(); ++k) {   // the matching bracket, past nested ones
            if (t[k] == oc) ++depth;
            else if (t[k] == cc && --depth == 0) { close = k; break; }
        }
        if (close != std::wstring::npos && crowds(t.substr(open + 1, close - open - 1))) {
            size_t start = open;
            while (start > 0 && iswspace(t[start - 1])) --start;   // with the space before it
            t.erase(start, close + 1 - start);
            from = start;
        } else {
            from = open + 1;   // kept (or unclosed): look at the groups inside it
        }
    }
    // Spotify-style " - 2011 Remaster" / " - Remastered 2009" suffixes.
    const size_t dash = t.rfind(L" - ");
    if (dash != std::wstring::npos && lower(t.substr(dash)).find(L"remaster") != std::wstring::npos) t.erase(dash);
    while (!t.empty() && iswspace(t.back())) t.pop_back();
    return t.empty() ? title : t;
}

std::wstring TrackLine(const std::wstring& title, const std::wstring& artist, const std::wstring& show) {
    if (artist.empty() || _wcsicmp(show.c_str(), L"title") == 0) return title;
    if (_wcsicmp(show.c_str(), L"artist") == 0) return artist;
    return _wcsicmp(show.c_str(), L"artist-title") == 0 ? artist + L" \u2014 " + title : title + L" \u2014 " + artist;
}
