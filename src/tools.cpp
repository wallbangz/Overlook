// The command-line tools: --preview and --demo, PNGs drawn with the clock's own renderer.
#include "app.h"
#include "roll.h"
#include "color.h"
#include "icons.h"
#include "weather.h"
#include "weatherline.h"
#include <cmath>

using namespace app;

// --preview <folder>: each monitor's clock drawn over its wallpaper, as set now and with
// macOS-like proportions (everything 15% larger, the date's capitals at 9.5% of the screen
// height, the weather and now-playing lines at SecondaryOpacity 70), as PNGs plus preview.txt
// with the settings each one used. A running clock is left alone.
// wallpaperOverride: an image to draw (filling each monitor) instead of the desktop's own (the
// text colour is still chosen from the desktop's wallpaper).
int RunPreview(std::wstring dir, const std::wstring& wallpaperOverride) {
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
    ClockRenderer r;   // local: released before CoUninitialize
    if (!r.Init()) return 1;
    g_s = LoadSettings();
    SYSTEMTIME t;
    GetLocalTime(&t);
    WeatherReading wr;
    const bool haveWeather = !g_s.weatherCity.empty() && WeatherLatest(g_s.weatherCity, wr);
    std::wstring media(1, icon::Music);
    media += L" Kerala — Bonobo";   // a sample track
    std::wstring report;
    int n = 0, rc = 0;
    for (const Wanted& w : WantedClocks()) {
        ++n;
        const MonitorInfo& mon = w.mon;
        const int monW = mon.rc.right - mon.rc.left, monH = mon.rc.bottom - mon.rc.top;
        std::wstring wall;
        int position = 4;
        COLORREF bg = 0;
        WallpaperFile(mon.rc, wall, position, bg);
        if (!wallpaperOverride.empty()) { wall = wallpaperOverride; position = 4; }
        for (int v = 0; v < 2; ++v) {
            Settings s = w.s;
            if (v == 1) {
                const double k = 1.15;
                s.timeSize *= k; s.dateSize *= k; s.gap *= k; s.weatherSize *= k; s.weatherGap *= k;
                s.secondaryOpacity = 70;
            }
            FrameLayout lay;
            if (!PrepareFitted(r, s, mon.dpi, FormatDate(t, s), FormatTime(t, s), haveWeather ? &wr : nullptr, NowUtc(),
                               g_s.weatherFahrenheit, lay, nullptr, nullptr, s.nowPlaying ? media : std::wstring(),
                               RoomFor(mon, s, s.horizontalOffset))) {
                rc = 1;
                continue;
            }
            const ClockGeometry& g = lay.g;
            if (v == 1) s.verticalPos = (0.095 * monH + g.anchorY - g.ink.top) * 100.0 / PositionBase(monW, monH);   // date capitals at 9.5% of the height
            RECT work = mon.work;
            OffsetRect(&work, -mon.rc.left, -mon.rc.top);
            const POINT pos = DesktopPos({ 0, 0, monW, monH }, work, mon.dpi, s, g);   // px on the monitor
            RECT ink = g.ink;
            int darkState = -1;
            COLORREF color = s.color;
            bool dark = false;
            WallpaperSample spread{};
            if (wallpaperOverride.empty()) {
                OffsetRect(&ink, mon.rc.left + pos.x, mon.rc.top + pos.y);
                ChooseColour(s, mon, ink, darkState, color, dark);
                const Legibility leg = LegibilityAt(s, mon, lay, { mon.rc.left + pos.x, mon.rc.top + pos.y }, color, dark);
                ApplyLegibility(s, leg, color, dark, lay);
            } else {   // the image given, filling the monitor (monitor px)
                OffsetRect(&ink, pos.x, pos.y);
                WallpaperSample ws;
                if (r.SampleImage(wall, { monW, monH }, ink, ws)) {
                    dark = s.autoContrast && ws.lightness > s.brightThreshold;
                    color = TintColor(dark ? s.darkColor : s.color, ws, s.tint / 100.0);
                }
                RECT lines = g.lines;
                OffsetRect(&lines, pos.x, pos.y);
                if (s.adaptiveLegibility && r.SampleImage(wall, { monW, monH }, lines, spread)) {
                    const Legibility leg = LegibleChoice(s, spread, color, dark);
                    ApplyLegibility(s, leg, color, dark, lay);
                }
            }
            auto bmp = r.RenderFrame(lay, color, dark);
            wchar_t name[64], line[512];
            swprintf_s(name, L"preview-%d-%s.png", n, v ? L"proposed" : L"now");
            if (!bmp || !r.SaveScene(dir + name, { monW, monH }, { { wall, 1.f } }, position, bg,
                                       { { bmp.Get(), { (float)pos.x, (float)pos.y }, 1.f } },
                                       (float)std::min(1.0, 1920.0 / monW))) rc = 1;
            if (!wallpaperOverride.empty()) {
                swprintf_s(line, L"    behind the lines: L* %.0f..%.0f, mean %.0f\r\n", spread.lightLo, spread.lightHi, spread.lightness);
                report += line;
            }
            swprintf_s(line, L"%s  %s (%dx%d, %u dpi): TimeSize=%g DateSize=%g Gap=%g WeatherSize=%g WeatherGap=%g "
                             L"SecondaryOpacity=%g VerticalPosition=%.1f; date capitals at %.1f%% of the height; "
                             L"%s text, legibility boost %.1f\r\n",
                       name, mon.name.empty() ? mon.device.c_str() : mon.name.c_str(), monW, monH, mon.dpi, s.timeSize,
                       s.dateSize, s.gap, s.weatherSize, s.weatherGap, s.secondaryOpacity, s.verticalPos,
                       (pos.y + g.ink.top) * 100.0 / monH, dark ? L"dark" : L"light", lay.legibility);
            report += line;
        }
    }
    const std::string u8 = "\xEF\xBB\xBF" + [&] {
        const int len = WideCharToMultiByte(CP_UTF8, 0, report.c_str(), (int)report.size(), nullptr, 0, nullptr, nullptr);
        std::string out(len, '\0');
        WideCharToMultiByte(CP_UTF8, 0, report.c_str(), (int)report.size(), out.data(), len, nullptr, nullptr);
        return out;
    }();
    HANDLE h = CreateFileW((dir + L"preview.txt").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) { DWORD wr2 = 0; WriteFile(h, u8.data(), (DWORD)u8.size(), &wr2, nullptr); CloseHandle(h); }
    return n ? rc : 1;
}

// --demo <folder> <dark image> <light image>: PNG frames (30 fps, half size) for the README's
// animations, drawn with the clock's own renderer and transition, the compositor's curves
// reproduced here: a minute change (14:19 -> 14:20) and a wallpaper change from the dark image
// to the light one. Default settings, made-up weather and track. Also demo-still.png.
int RunDemo(std::wstring dir, const std::wstring& darkBg, const std::wstring& lightBg) {
    if (!dir.empty() && dir.back() != L'\\' && dir.back() != L'/') dir += L'\\';
    if (!g_r.Init()) return 1;
    const Settings s;   // what a new user gets
    MonitorInfo mon;
    mon.rc = { 0, 0, 2560, 1440 };
    mon.dpi = 120;
    const SIZE monSz{ 2560, 1440 };
    WeatherReading w;
    w.valid = true; w.code = 1; w.isDay = true; w.temp = 18; w.high = 21; w.low = 12;
    GetSystemTimeAsFileTime(&w.fetchedUtc);
    std::wstring demoTrack(1, icon::Music);
    demoTrack += L" Kerala — Bonobo";
    Clock c;
    c.mon = mon;
    c.s = s;
    c.winRc = mon.rc;

    // The demo day, Saturday 27 June 2026 (a waxing gibbous moon at night), at h:m local time, as UTC ticks (the weather line's "now").
    auto utcAt = [](int h, int m) {
        SYSTEMTIME local{}, utc{};
        local.wYear = 2026; local.wMonth = 6; local.wDay = 27; local.wDayOfWeek = 6; local.wHour = (WORD)h; local.wMinute = (WORD)m;
        TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc);
        FILETIME ft{};
        SystemTimeToFileTime(&utc, &ft);
        return (ULONGLONG(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    };
    auto make = [&](int h, int m, const std::wstring& bgPath, Shown& f, const WeatherReading* wx = nullptr,
                    const std::wstring* track = nullptr) {
        SYSTEMTIME t{};
        t.wYear = 2026; t.wMonth = 6; t.wDay = 27; t.wDayOfWeek = 6; t.wHour = (WORD)h; t.wMinute = (WORD)m;
        const std::wstring date = FormatDate(t, s), time = FormatTime(t, s);
        const std::wstring& media = track ? *track : demoTrack;
        WeatherReading rd = wx ? *wx : w;
        const ULONGLONG now = utcAt(h, m);
        rd.fetchedUtc = { (DWORD)now, (DWORD)(now >> 32) };
        std::wstring weather;
        if (!PrepareFitted(g_r, s, mon.dpi, date, time, &rd, now, false, f.lay, &weather, nullptr, media)) return false;
        const ClockGeometry& g = f.lay.g;
        const POINT pos{ monSz.cx / 2 - g.anchorX, (int)lround(PositionBase(monSz.cx, monSz.cy) * s.verticalPos / 100.0) - g.anchorY };
        RECT ink = g.ink;
        OffsetRect(&ink, pos.x, pos.y);
        WallpaperSample ws;
        f.color = s.color;
        f.dark = false;
        if (g_r.SampleImage(bgPath, monSz, ink, ws)) {
            f.dark = s.autoContrast && ws.lightness > s.brightThreshold;
            f.color = TintColor(f.dark ? s.darkColor : s.color, ws, s.tint / 100.0);
        }
        RECT lines = g.lines;
        OffsetRect(&lines, pos.x, pos.y);
        if (s.adaptiveLegibility && g_r.SampleImage(bgPath, monSz, lines, ws)) {
            const Legibility leg = LegibleChoice(s, ws, f.color, f.dark);
            ApplyLegibility(s, leg, f.color, f.dark, f.lay);
        }
        f.rc = { pos.x, pos.y, pos.x + g.width, pos.y + g.height };
        f.win = mon.rc;
        wchar_t col[64];
        swprintf_s(col, L"|%06X|%.0f|%d|%.2f", (unsigned)f.color, s.opacity, f.dark ? 1 : 0, f.lay.legibility);
        f.dateKey = date + col;
        f.weatherKey = weather + col;
        f.mediaKey = media + col;
        f.key = f.dateKey + L"|" + time + L"|" + weather + L"|" + f.mediaKey;
        f.bmp = g_r.RenderFrame(f.lay, f.color, f.dark);
        return f.bmp != nullptr;
    };
    using Walls = std::vector<ClockRenderer::SceneWall>;
    using Parts = std::vector<ClockRenderer::ScenePart>;
    constexpr int kFps = 30;
    constexpr float kScale = 0.5f;
    int rc = 0;
    auto save = [&](const wchar_t* prefix, int& n, const Walls& walls, const Parts& parts) {
        wchar_t name[64];
        swprintf_s(name, L"%s-%03d.png", prefix, n++);
        if (!g_r.SaveScene(dir + name, monSz, walls, 4, 0, parts, kScale)) rc = 1;
    };
    auto at = [](const Shown& f) { return D2D1_POINT_2F{ (float)f.rc.left, (float)f.rc.top }; };
    auto smooth = [](double u) { return u * u * (3 - 2 * u); };
    // The transition's layers at progress u (0..1) of the clock's own fade, as Animate runs them.
    auto layersAt = [&](const Capture& cap, double u) {
        Parts parts;
        const double e = smooth(std::clamp(u, 0.0, 1.0));
        for (const auto& l : cap.layers) {
            const float x = (float)(l.x0 + (l.x1 - l.x0) * e), y = (float)(l.y0 + (l.y1 - l.y0) * e);
            if (l.kind == ClockRenderer::AnimLayer::Roll) {
                const double r = (u - l.begin) / l.length;
                const float gx = x - l.x1, gy = y - l.y1, pitch = roll::Pitch(l.top, l.bottom), up = (float)(pitch * roll::Move(r));
                for (const roll::Band& b : roll::Bands(l.top, l.bottom)) {
                    parts.push_back({ l.old, { l.oldX - (l.x0 - l.x1) + gx, l.oldY - (l.y0 - l.y1) + gy - up },
                                      (float)roll::SeenLeaving(b.seen, r), b.top + gy, b.bottom + gy });
                    parts.push_back({ l.bmp, { l.x1 + gx, l.y1 + gy + pitch - up }, (float)roll::SeenComing(b.seen, r), b.top + gy, b.bottom + gy });
                }
                continue;
            }
            double o = 1;
            if (l.kind == ClockRenderer::AnimLayer::FadeIn) o = e;
            if (l.kind == ClockRenderer::AnimLayer::FadeOut) o = 1 - cap.alpha * e <= 1e-6 ? 0 : (1 - e) / (1 - cap.alpha * e);
            parts.push_back({ l.bmp, { x, y }, (float)o });
        }
        return parts;
    };
    auto capture = [&](const Shown& from, Shown& to, double fadeMs, Capture& cap) {
        g_fadeMs = fadeMs;
        c.cur = std::move(to);
        g_capture = &cap;
        const bool ok = StartTransition(c, from);
        g_capture = nullptr;
        g_fadeMs = 0;
        to = std::move(c.cur);
        return ok;
    };

    {   // 1. The minute changes: 14:19 -> 14:20 (the "14:" stays, "19" rolls up to "20").
        Shown a, b;
        Capture cap;
        if (!make(14, 19, darkBg, a) || !make(14, 20, darkBg, b) || !capture(a, b, 0, cap)) return 1;
        const Walls walls{ { darkBg, 1.f } };
        int n = 0;
        for (int i = 0; i < kFps * 6 / 10; ++i) save(L"minute", n, walls, { { a.bmp.Get(), at(a), 1.f } });
        const int frames = (int)lround(cap.seconds * kFps);
        for (int i = 0; i <= frames; ++i) save(L"minute", n, walls, layersAt(cap, (double)i / frames));
        for (int i = 0; i < kFps; ++i) save(L"minute", n, walls, { { b.bmp.Get(), at(b), 1.f } });
        if (!g_r.SaveScene(dir + L"demo-still.png", monSz, walls, 4, 0, { { b.bmp.Get(), at(b), 1.f } }, 0.75f)) rc = 1;
    }
    {   // 2. The wallpaper changes from dark to light. Windows crossfades it over ~1.2 s; the clock
        // starts once Windows names the new image (~0.4 s in) and ends with it, as on the desktop.
        Shown a, b;
        Capture cap;
        constexpr double kWall = 1.2, kStart = 0.4;
        if (!make(14, 20, darkBg, a) || !make(14, 20, lightBg, b) || !capture(a, b, (kWall - kStart) * 1000, cap)) return 1;
        int n = 0;
        for (int i = 0; i < kFps * 6 / 10; ++i) save(L"wallpaper", n, { { darkBg, 1.f } }, { { a.bmp.Get(), at(a), 1.f } });
        const int frames = (int)lround(kWall * kFps);
        for (int i = 0; i <= frames; ++i) {
            const double t = (double)i / kFps;
            const Walls walls{ { darkBg, 1.f }, { lightBg, (float)smooth(std::min(1.0, t / kWall)) } };
            if (t < kStart) save(L"wallpaper", n, walls, { { a.bmp.Get(), at(a), 1.f } });
            else save(L"wallpaper", n, walls, layersAt(cap, (t - kStart) / (kWall - kStart)));
        }
        for (int i = 0; i < kFps; ++i) save(L"wallpaper", n, { { lightBg, 1.f } }, { { b.bmp.Get(), at(b), 1.f } });
    }
    {   // 3. The weather line through a day: each extra appears only when it matters, and each new
        // reading crossfades in (the time glides when it changes too).
        struct Step { int h, m; WeatherReading w; };
        std::vector<Step> steps;
        auto base = [](int code, double temp, double high, double low, bool day = true) {
            WeatherReading r;
            r.valid = true; r.code = code; r.isDay = day; r.temp = temp; r.high = high; r.low = low; r.latitude = 40;
            return r;
        };
        steps.push_back({ 10, 5, base(0, 19, 27, 15) });                                 // clear
        { auto r = base(0, 30, 31, 18); r.uvIndex = 9; r.euAqi = 64; steps.push_back({ 13, 40, r }); }   // hot: UV, air
        { auto r = base(3, 22, 24, 17); r.rainChance = 70; r.rainAtUtc = utcAt(16, 0); steps.push_back({ 14, 20, r }); }   // rain later
        { auto r = base(2, 16, 23, 15); r.hasApparent = true; r.apparent = 12; r.hasWind = true; r.windSpeed = 38;
          r.windDir = 315; steps.push_back({ 17, 35, r }); }                              // windy, feels colder
        { auto r = base(1, 19, 23, 15); r.sunUtc[1] = utcAt(21, 5); steps.push_back({ 19, 50, r }); }   // sunset soon
        steps.push_back({ 23, 15, base(0, 15, 23, 14, false) });                         // clear night: the moon
        const std::wstring none;
        std::vector<Shown> frames(steps.size());
        for (size_t i = 0; i < steps.size(); ++i)
            if (!make(steps[i].h, steps[i].m, darkBg, frames[i], &steps[i].w, &none)) return 1;
        const Walls walls{ { darkBg, 1.f } };
        int n = 0;
        for (size_t i = 0; i < frames.size(); ++i) {
            for (int k = 0; k < kFps * 16 / 10; ++k) save(L"weather", n, walls, { { frames[i].bmp.Get(), at(frames[i]), 1.f } });
            if (i + 1 == frames.size()) break;
            Shown next;
            if (!make(steps[i + 1].h, steps[i + 1].m, darkBg, next, &steps[i + 1].w, &none)) return 1;
            Capture cap;
            if (!capture(frames[i], next, 0, cap)) return 1;
            const int fr = (int)lround(cap.seconds * kFps);
            for (int k = 0; k <= fr; ++k) save(L"weather", n, walls, layersAt(cap, (double)k / fr));
        }
    }
    return rc;
}

