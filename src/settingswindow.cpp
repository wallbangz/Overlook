// The settings window: a Windows 11 style page set drawn with Direct2D/DirectWrite (sharp at any
// DPI, light/dark/high contrast), one native EDIT control reused for text entry, and UI
// Automation (settingsuia.cpp). Every change is written straight into Overlook.ini with IniDoc,
// which keeps comments and the user's own values, and applied through the clock's usual reload.
#include "settingsui.h"
#include "settings.h"
#include "newsettings.h"
#include "strutil.h"
#include "update.h"
#include "desktop.h"
#include "../res/resource.h"
#define OVERLOOK_WIDEN2(s) L##s
#define OVERLOOK_WIDEN(s) OVERLOOK_WIDEN2(s)
#define OVERLOOK_VERSION_W OVERLOOK_WIDEN(OVERLOOK_VERSION_STR)
#include <windowsx.h>
#include <dwmapi.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shellscalingapi.h>
#include <initguid.h>   // CLSID_AccPropServices and the PROPID_ACC_ GUIDs, defined here
#include <oleacc.h>
#include <wincodec.h>
#include <cmath>
#include <cwchar>
#include <cwctype>
#include <algorithm>

namespace sw {

namespace {

const wchar_t kClass[] = L"OverlookSettings";
enum : UINT_PTR { TIMER_SLIDER = 1, TIMER_PREVIEW = 2, TIMER_THEME = 3, TIMER_SPIN = 4, TIMER_FILE = 5 };
enum : UINT { WM_APP_MOVEFOCUS = WM_APP + 40, WM_APP_DEBUG = WM_APP + 42, WM_APP_PREVIEW = WM_APP + 43,
              WM_APP_POPUP = WM_APP + 44 };   // (+41: UI Automation Invoke)

// Left pane and content geometry, DIPs.
const float kPaneW = 280, kNavTop = 100, kNavH = 36, kNavGap = 4, kTitleH = 76, kCardGap = 4, kPad = 16;
const float kPageAnimSec = 0.3f, kDrillSlide = 80, kPageRise = 40;   // page transitions (StartPageAnim)
// Movements inside the window, s: Windows 11's own durations (a press, controls and lists, the page marker).
const float kPressSec = 0.083f, kHoverSec = 0.083f, kControlSec = 0.167f, kMarkerSec = 0.25f, kPreviewSec = 0.25f;
const float kBusyMinSec = 0.6f;   // the update button's ring stays this long, so a quick answer isn't a flicker
const float kMaxCardW = 1000, kCtlH = 32;
const float kIconCol = 52;      // a card's text column when it has an icon: 16 inset + 20 glyph + 16 gap
const float kFooterH = 32;      // the DEBUG MODE strip under the content, in debug mode
const float kCautionText = 44;  // a caution note's text column: 16 inset + 16 glyph + 12 gap
// The pages, in the left pane's order. The ones from kGeneralPage on are the same on every monitor: a line sets them
// apart, and "Settings for" is greyed there.
const int kClockPage = 0, kLookPage = 1, kWeatherPage = 2, kPlayingPage = 3, kSaverPage = 4, kGeneralPage = 5, kAboutPage = 6;
const int kDebugPage = 7;       // the last page, listed only in debug mode
const float kNavLine = 12;      // the room for that line
const int kSubBase = 100;        // Ctl::page of a sub-page's controls is kSubBase + its index in subs_
const int kSubWeatherEffects = 0;   // Weather > Effects
const int kSubWeatherLine = 1;      // Weather > Weather line
const wchar_t kCopyText[] = L"Copy";
const wchar_t kTagline[] = L"A living clock for the Windows 11 desktop.";
const wchar_t kTagText[] = L"All monitors";   // beside an app-wide setting's title while a monitor is chosen

std::unique_ptr<Window> g_win;
std::wstring g_updateText;   // the General page's update status as last shown (to announce changes)

D2D1_COLOR_F Rgb(int r, int g, int b, float a = 1) { return D2D1::ColorF(r / 255.f, g / 255.f, b / 255.f, a); }
D2D1_COLOR_F FromRef(COLORREF c) { return Rgb(GetRValue(c), GetGValue(c), GetBValue(c)); }
COLORREF ToRef(const D2D1_COLOR_F& c) { return RGB((int)(c.r * 255 + 0.5f), (int)(c.g * 255 + 0.5f), (int)(c.b * 255 + 0.5f)); }
D2D1_RECT_F Inflate(D2D1_RECT_F r, float dx, float dy) { return { r.left - dx, r.top - dy, r.right + dx, r.bottom + dy }; }
bool Inside(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
bool Empty(const D2D1_RECT_F& r) { return r.right <= r.left || r.bottom <= r.top; }

D2D1_COLOR_F Mix(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float k) {
    return { a.r + (b.r - a.r) * k, a.g + (b.g - a.g) * k, a.b + (b.b - a.b) * k, a.a + (b.a - a.a) * k };
}
D2D1_COLOR_F Faded(D2D1_COLOR_F c, float k) { c.a *= k; return c; }

// Windows' "Animation effects" switch (Settings > Accessibility > Visual effects).
bool AnimationsOn() {
    BOOL on = TRUE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0) && on;
}

// A cubic Bezier timing curve from (0,0) to (1,1), as in Windows' motion guidance: y at x = p.
float Bezier(float p, float x1, float y1, float x2, float y2) {
    if (p <= 0) return 0;
    if (p >= 1) return 1;
    const auto at = [](float t, float a, float b) { const float u = 1 - t; return 3 * u * u * t * a + 3 * u * t * t * b + t * t * t; };
    float lo = 0, hi = 1;
    for (int i = 0; i < 18; ++i) { const float t = (lo + hi) / 2; (at(t, x1, x2) < p ? lo : hi) = t; }
    return at((lo + hi) / 2, y1, y2);
}
float EaseIn(float p) { return Bezier(p, 0, 0, 0, 1); }            // something entering: fast, then settling
float EaseMove(float p) { return Bezier(p, 0.55f, 0.55f, 0, 1); }  // something already there, moving to a new place

// A Windows program by its full path, so a file of that name elsewhere is never run instead.
std::wstring SystemExe(const wchar_t* name) {
    wchar_t dir[MAX_PATH];
    const UINT n = GetSystemDirectoryW(dir, MAX_PATH);
    return n && n < MAX_PATH ? std::wstring(dir) + L"\\" + name : name;
}

std::wstring Fmt(double v, int decimals) {
    wchar_t buf[64];
    swprintf_s(buf, L"%.*f", decimals, v);
    std::wstring s = buf;
    if (s.find(L'.') != std::wstring::npos) {
        while (!s.empty() && s.back() == L'0') s.pop_back();
        if (!s.empty() && s.back() == L'.') s.pop_back();
    }
    if (s == L"-0") s = L"0";
    return s;
}

// Position as the clock reads it: "center" is centre, and what it doesn't know is top. One of the list's values.
std::wstring PlaceName(const std::wstring& v) {
    Settings s;
    s.position = Trim(v);
    const Place p = PlaceOf(s);
    if (!p.corner) return p.centre ? L"centre" : L"top";
    return std::wstring(p.bottom ? L"bottom-" : L"top-") + (p.right ? L"right" : L"left");
}
const Option kPlaces[] = { { L"top", L"Top centre" }, { L"centre", L"Centre" }, { L"top-left", L"Top left" }, { L"top-right", L"Top right" },
                           { L"bottom-left", L"Bottom left" }, { L"bottom-right", L"Bottom right" } };

// "#abc", "abc", "#AABBCC" -> "#AABBCC"; "" if it isn't a colour.
std::wstring NormalColor(std::wstring s) {
    s = Trim(s);
    if (!s.empty() && s[0] == L'#') s.erase(0, 1);
    if (s.size() == 3) s = { s[0], s[0], s[1], s[1], s[2], s[2] };
    if (s.size() != 6) return L"";
    for (auto& c : s) { if (!iswxdigit(c)) return L""; c = (wchar_t)towupper(c); }
    return L"#" + s;
}

// "9:59" -> "09:59"; "" if it isn't a time.
std::wstring NormalTime(const std::wstring& s) {
    const int m = ParseHm(Trim(s));
    wchar_t hm[8] = L"";
    if (m >= 0) swprintf_s(hm, L"%02d:%02d", m / 60, m % 60);
    return hm;
}

COLORREF ParseColor(const std::wstring& v, COLORREF def) {
    const std::wstring n = NormalColor(v);
    if (n.empty()) return def;
    const unsigned long x = wcstoul(n.c_str() + 1, nullptr, 16);
    return RGB((x >> 16) & 0xFF, (x >> 8) & 0xFF, x & 0xFF);
}

std::vector<std::wstring> SplitSemi(const std::wstring& v) {
    std::vector<std::wstring> out;
    size_t from = 0;
    while (from <= v.size()) {
        const size_t semi = v.find(L';', from);
        std::wstring item = Trim(v.substr(from, semi == std::wstring::npos ? std::wstring::npos : semi - from));
        if (!item.empty()) out.push_back(item);
        if (semi == std::wstring::npos) break;
        from = semi + 1;
    }
    return out;
}

std::wstring DateSample(const std::wstring& format, const std::wstring& locale) {
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t buf[256];
    if (format.empty() || !GetDateFormatEx(locale.empty() ? L"en-US" : locale.c_str(), 0, &st, format.c_str(), buf,
                                           ARRAYSIZE(buf), nullptr))
        return L"";
    return buf;
}

std::wstring LocaleName(const std::wstring& locale) {
    wchar_t buf[200];
    if (locale.empty() || !GetLocaleInfoEx(locale.c_str(), LOCALE_SLOCALIZEDDISPLAYNAME, buf, ARRAYSIZE(buf))) return L"";
    return buf;
}


bool AppsLight() {
    DWORD v = 1, cb = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &cb);
    return v != 0;
}

// What a Copy control says until it has copied (the Debug page's card keeps its title).
const wchar_t* RestLabel(const Ctl& c) { return c.action == kCopyReport ? L"Copy report" : kCopyText; }

// The key a control sets, for its mark as new (the profile's list isn't bound to its key).
std::wstring KeyOf(const Ctl& c) { return c.action == kProfile ? L"Profile" : c.key; }

}   // namespace

// ================================================================== model

Window::Window(HINSTANCE inst, const SettingsHost& host) : inst_(inst), host_(host) {}

Window::~Window() {
    if (editFont_) DeleteObject(editFont_);
    if (editBrush_) DeleteObject(editBrush_);
    for (HICON h : icons_) if (h) DestroyIcon(h);
}

void Window::BuildControls() {
    ctls.clear();
    pages_.clear();
    subs_.clear();
    sub_ = -1;
    crumb_ = -1;
    int expSeq = 0, curExp = 0;   // expanders: the last id given, and the one whose children are being added
    auto PG = [&](int page) -> Page& { return page >= kSubBase ? subs_[page - kSubBase] : pages_[page]; };
    // A control bound to an ini key takes its default and app-wide flag from the key table
    // (settings.h); def is only for controls without a key.
    auto add = [&](Kind k, int page, const wchar_t* key, const wchar_t* label, const wchar_t* desc,
                   const wchar_t* def = L"") -> int {
        Ctl c;
        c.id = (int)ctls.size() + 1;
        c.kind = k; c.page = page; c.key = key; c.label = label; c.desc = desc; c.defValue = def;
        if (const KeyDef* kd = *key ? FindKey(key) : nullptr) {
            c.defValue = DefaultText(*kd);
            c.appWide = kd->appWide;
            if (kd->n) { c.clampLo = kd->lo; c.clampHi = kd->hi; }
        }
        ctls.push_back(c);
        return (int)ctls.size() - 1;
    };
    auto slider = [&](int page, const wchar_t* key, const wchar_t* label, const wchar_t* desc,
                      double lo, double hi, double step, double big, const wchar_t* unit, int decimals = 0) {
        const int i = add(Kind::Slider, page, key, label, desc);
        Ctl& c = ctls[i];
        c.lo = lo; c.hi = hi; c.step = step; c.big = big; c.unit = unit; c.decimals = decimals;
        return i;
    };
    auto reset = [&](int owner) {
        const int i = add(Kind::Reset, ctls[owner].page, L"", L"Reset", L"", L"");
        ctls[i].owner = owner;
        return i;
    };
    // Items added while an expander is open (between expander() and endExp()) become its children.
    auto place = [&](int page, Item it) {
        it.inExp = curExp;
        for (int i : it.ctls) ctls[i].inExp = curExp;
        PG(page).items.push_back(it);
    };
    auto header = [&](int page, const wchar_t* text) { curExp = 0; Item it; it.header = text; PG(page).items.push_back(it); };
    auto note = [&](int page, const wchar_t* text, Note kind) {
        Item it; it.note = text; it.noteKind = kind; place(page, it);
    };
    // A row: its controls, then (for per-monitor settings) its Reset, which is drawn in the card's
    // bottom strip: after the setting in the focus order. `icon` is the glyph in the card's left column,
    // or `iconText` a text icon in its place (children of an expander have neither).
    auto row = [&](std::initializer_list<int> ids, wchar_t icon = 0, const wchar_t* iconText = nullptr) {
        Item it;
        const Ctl first = ctls[*ids.begin()];   // (a copy: reset() grows ctls)
        for (int i : ids) it.ctls.push_back(i);
        if (!first.appWide && !first.key.empty() && first.monitorId.empty()) it.ctls.push_back(reset(*ids.begin()));
        it.icon = curExp ? 0 : icon;
        it.iconText = curExp ? nullptr : iconText;
        place(first.page, it);
    };
    // An expander: a header row (the main control, then its chevron) and, until the next header() or a
    // card outside it (endExp), the rows added after it inside the same card. With no main control the
    // header is just a title and a line (`title`, `sub`). `openWhen`: see Item.
    auto expander = [&](int page, std::initializer_list<int> ids, wchar_t icon, const wchar_t* openWhen,
                        const wchar_t* title = L"", const wchar_t* sub = L"") {
        curExp = 0;
        const int first = ids.size() ? *ids.begin() : -1;
        const int ch = add(Kind::Chevron, page, L"", first >= 0 ? ctls[first].label.c_str() : title, sub, L"");
        ctls[ch].exp = ++expSeq;
        std::vector<int> all(ids);
        all.push_back(ch);
        if (first < 0) ctls[ch].cardHit = true;
        const Ctl f = ctls[all[0]];
        Item it;
        for (int i : all) it.ctls.push_back(i);
        if (f.kind != Kind::Chevron && !f.appWide && !f.key.empty() && f.monitorId.empty()) it.ctls.push_back(reset(all[0]));
        it.icon = icon;
        it.expId = expSeq;
        it.openWhen = openWhen;
        PG(page).items.push_back(it);
        curExp = expSeq;
    };
    auto endExp = [&]() { curExp = 0; };
    // A paragraph inside an expander.
    auto para = [&](int page, const wchar_t* text) { Item it; it.note = text; place(page, it); };
    // A card that opens something outside the window (a Windows settings page, a web page).
    auto linkCard = [&](int page, const wchar_t* title, const wchar_t* desc, wchar_t icon, const std::wstring& url,
                        const wchar_t* args = L"") {
        curExp = 0;
        const int i = add(Kind::Link, page, L"", title, desc, L"");
        Ctl& c = ctls[i];
        c.action = kUrl; c.url = url; c.args = args; c.look = LinkLook::Card; c.icon = icon;
        Item it; it.ctls = { i };
        PG(page).items.push_back(it);
        return i;
    };
    // A card that does something (Copy report, Open log folder), drawn like a link card.
    auto actionCard = [&](int page, const wchar_t* title, const wchar_t* desc, wchar_t icon, Action a) {
        curExp = 0;
        const int i = add(Kind::Link, page, L"", title, desc, L"");
        Ctl& c = ctls[i];
        c.action = a; c.look = LinkLook::Card; c.icon = icon;
        Item it; it.ctls = { i };
        PG(page).items.push_back(it);
        return i;
    };
    // The last line of a page: Windows' own pages for what its settings depend on, as links in a row.
    struct WinLink { const wchar_t *title, *desc; std::wstring url; const wchar_t* args = L""; };
    auto inWindows = [&](int page, std::initializer_list<WinLink> links) {
        curExp = 0;
        Item it;
        it.note = L"In Windows:";
        for (auto& l : links) {
            const int i = add(Kind::Link, page, L"", l.title, l.desc, L"");
            Ctl& c = ctls[i];
            c.action = kUrl; c.url = l.url; c.args = l.args; c.look = LinkLook::Line;
            it.ctls.push_back(i);
        }
        PG(page).items.push_back(it);
    };
    // The page footer: the reference for every setting.
    const std::wstring repo = L"https://github.com/wallbangz/Overlook";
    auto footer = [&](int page) {
        curExp = 0;
        const int i = add(Kind::Link, page, L"", L"Every setting explained", L"Opens docs/DETAILS.md on GitHub", L"");
        Ctl& c = ctls[i];
        c.action = kUrl; c.url = repo + L"/blob/main/docs/DETAILS.md"; c.look = LinkLook::Footer; c.icon = 0xE897;
        Item it; it.ctls = { i };
        PG(page).items.push_back(it);
    };

    // Left pane
    {
        const int s = add(Kind::Combo, -1, L"", L"Settings for", L"", L"0");
        ctls[s].action = kScope;
        static const struct { const wchar_t* name; wchar_t icon; unsigned tint; } kPages[] = {
            { L"Clock", 0xE121, 0x64B5FF }, { L"Look", 0xE790, 0xFF9F0A }, { L"Weather", 0xE753, 0x5AC8FA },
            { L"Now playing", 0xEC4F, 0xFF375F }, { L"Screensaver", 0xE786, 0xBF5AF2 },
            { L"General", 0xE713, 1 }, { L"About", 0xE946, 1 },   // 1: the text colour (a grey glyph was too faint in light mode)
            { L"Debug", 0xEBE8, 0 },   // kDebugPage (Bug), in the caution colour; hidden unless DebugMode=1
        };
        for (int p = 0; p < (int)ARRAYSIZE(kPages); ++p) {
            Page pg; pg.name = kPages[p].name; pg.icon = kPages[p].icon; pg.tint = kPages[p].tint;
            pages_.push_back(pg);
            const int n = add(Kind::NavItem, -1, L"", kPages[p].name, L"", L"");
            ctls[n].owner = p;
            if (p == kDebugPage) { debugNav_ = n; ctls[n].visible = false; }
        }
        const int u = add(Kind::Button, -1, L"", L"Undo changes", L"Puts Overlook.ini back as it was when this window opened", L"");
        ctls[u].action = kUndo;
        const int o = add(Kind::Link, -1, L"", L"More settings in Overlook.ini", L"Opens the file in your text editor", L"");
        ctls[o].action = kOpenIni;
        // The DEBUG MODE footer: drawn under the content on every page, exposed as text.
        debugLabel_ = add(Kind::Static, -1, L"", L"Debug mode is on", L"Ctrl+Shift+D turns it off", L"");
        ctls[debugLabel_].visible = false;
        // Above it, while Overlook.ini can't be read or saved: why a change only gave a warning sound.
        fileNote_ = add(Kind::Static, -1, L"", L"", L"", L"");
        ctls[fileNote_].action = kFileNote;
        ctls[fileNote_].visible = false;
        // A sub-page's title is "<page> > <sub-page>": the page's name is this link, back one level.
        crumb_ = add(Kind::Link, -1, L"", L"Weather", L"Back to the page", L"");
        ctls[crumb_].action = kBack;
        ctls[crumb_].look = LinkLook::Crumb;
        ctls[crumb_].visible = false;
        allSeen_ = add(Kind::Link, -1, L"", L"Mark all as seen", L"Takes the mark off every new setting, on every page", L"");
        ctls[allSeen_].action = kAllSeen;
        ctls[allSeen_].look = LinkLook::Title;
        ctls[allSeen_].visible = false;   // (Layout)
        Page eff; eff.name = L"Effects";   // kSubWeatherEffects
        subs_.push_back(eff);
        Page line; line.name = L"Weather line";   // kSubWeatherLine
        subs_.push_back(line);
    }

    // Each card shows its main setting; the ones used less are inside it, closed until its chevron is clicked. The
    // line under a closed card's title says what is in there (UpdateSummaries fills in the ones with values).

    // Clock: what it says, and how it changes
    expander(kClockPage, { add(Kind::Toggle, kClockPage, L"Hour24", L"24-hour clock", L"AM/PM, leading zero") }, 0, L"-");
    PG(kClockPage).items.back().iconText = L"24";
    {
        const int i = add(Kind::Toggle, kClockPage, L"ShowAmPm", L"Show AM/PM", L"In 12-hour mode");
        ctls[i].dependsOn = L"!Hour24";
        row({ i });
    }
    row({ add(Kind::Toggle, kClockPage, L"LeadingZero", L"Leading zero", L"07:05 instead of 7:05") });
    {
        const int i = add(Kind::EditCombo, kClockPage, L"DateFormat", L"Date format", L"");
        for (const wchar_t* f : { L"dddd, MMMM d", L"dddd, d MMMM", L"dddd d MMMM", L"ddd, MMM d", L"ddd d MMM",
                                  L"dddd, MMMM d, yyyy", L"dddd, d MMMM yyyy", L"d MMMM yyyy", L"yyyy-MM-dd" })
            ctls[i].options.push_back({ f, L"" });   // labels: samples, filled in by LoadValues
        ctls[i].boxWidth = 260;
        expander(kClockPage, { i }, 0xE787, L"-");
        const int l = add(Kind::EditCombo, kClockPage, L"DateLocale", L"Date language", L"");
        for (const wchar_t* loc : { L"en-US", L"en-GB", L"pt-PT", L"pt-BR", L"es-ES", L"fr-FR", L"de-DE", L"it-IT",
                                    L"nl-NL", L"sv-SE", L"pl-PL", L"ja-JP" })
            ctls[l].options.push_back({ loc, LocaleName(loc) });
        ctls[l].boxWidth = 260;
        row({ l });
        para(kClockPage, L"d 1 \u00B7 dd 01 \u00B7 ddd Tue \u00B7 dddd Tuesday \u00B7 M 12 \u00B7 MMM Dec \u00B7 MMMM December \u00B7 yy 26 \u00B7 yyyy 2026. "
                L"Text in 'quotes' stays as written.");
        endExp();
    }
    {
        const int i = slider(kClockPage, L"TransitionMs", L"Minute transition", L"How long the change to the next minute takes",
                             0, 2000, 50, 250, L" ms");
        ctls[i].zeroText = L"Off";
        row({ i }, 0xE916);
        const int y = add(Kind::Combo, kClockPage, L"TransitionStyle", L"Changing digits", L"Roll up like a counter, or fade into the next one");
        ctls[y].options = { { L"roll", L"Roll" }, { L"fade", L"Fade" } };
        row({ y }, 0xE8CB);
    }

    // Look: where and how big, colour, opacity and shadow, night and OLED care. The live preview comes first.
    { Item it; it.noteKind = kPreview; PG(kLookPage).items.push_back(it); }
    header(kLookPage, L"Position and size");
    {
        const int p = add(Kind::Combo, kLookPage, L"Position", L"Position", L"In a corner the clock is smaller, with the weather beside the time");
        ctls[p].options.assign(std::begin(kPlaces), std::end(kPlaces));
        expander(kLookPage, { p }, kIcoPosition, L"");
        const int v = slider(kLookPage, L"VerticalPosition", L"Vertical position", L"% of the screen height (width on a portrait screen), from the top",
                             0, 100, 0.1, 1, L" %", 1);
        ctls[v].dependsOn = L"Position=top";
        row({ v });
        endExp();
    }
    expander(kLookPage, {}, 0xE8E9, L"-", L"Text size");
    row({ slider(kLookPage, L"TimeSize", L"Time size", L"Font size, in pixels at 100 % display scale", 40, 400, 1, 10, L"") });
    row({ slider(kLookPage, L"DateSize", L"Date size", L"Font size, in pixels at 100 % display scale", 8, 120, 1, 4, L"") });
    header(kLookPage, L"Colour and legibility");
    {
        const int sw = add(Kind::Color, kLookPage, L"Color", L"Text colour", L"");
        const int hex = add(Kind::Edit, kLookPage, L"Color", L"Text colour, hex", L"");
        ctls[hex].boxWidth = 104;
        expander(kLookPage, { sw, hex }, 0xE790, L"-");
        row({ add(Kind::Toggle, kLookPage, L"AutoContrast", L"Auto-contrast", L"Dark text on bright wallpapers") });
        row({ slider(kLookPage, L"Tint", L"Tint", L"Takes on the colour of the wallpaper behind it", 0, 100, 1, 10, L" %") });
    }
    expander(kLookPage, { slider(kLookPage, L"Opacity", L"Opacity", L"", 0, 100, 1, 10, L" %") }, kIcoOpacity, L"-");
    row({ slider(kLookPage, L"SecondaryOpacity", L"Weather and now-playing opacity", L"% of the clock's opacity, so the time stands out",
                 0, 100, 1, 10, L" %") });
    endExp();
    note(kLookPage, L"", kFaint);
    expander(kLookPage, { add(Kind::Toggle, kLookPage, L"Shadow", L"Shadow", L"") }, kIcoShadow, L"-");
    row({ add(Kind::Toggle, kLookPage, L"AdaptiveLegibility", L"Adapt to busy wallpapers",
              L"A stronger shadow and brighter weather and now playing where the wallpaper makes them hard to read") });
    header(kLookPage, L"Night and OLED care");
    {
        const int nd = add(Kind::Toggle, kLookPage, L"NightDim", L"Night dimming", L"Lower opacity between sunset and sunrise");
        expander(kLookPage, { nd }, 0xE708, L"");
        const int n = slider(kLookPage, L"NightOpacity", L"Night opacity", L"Used instead of Opacity at night", 0, 100, 1, 10, L" %");
        ctls[n].dependsOn = L"NightDim";
        row({ n });
        endExp();
    }
    row({ add(Kind::Toggle, kLookPage, L"PixelShift", L"Pixel shift", L"Moves the clock 1 px every 10 minutes, within a few pixels") }, kIcoPixelShift);
    inWindows(kLookPage, { { L"Background", L"Windows wallpaper: picture, slideshow or colour", L"ms-settings:personalization-background" },
                           { L"Colours", L"Light or dark mode for Windows and apps", L"ms-settings:colors" } });

    // Weather: where, then the weather line and the effects, each with a page of its own (subs_)
    note(kWeatherPage, L"", kCityEmpty);
    header(kWeatherPage, L"Location");
    {
        const int c = add(Kind::Edit, kWeatherPage, L"WeatherCity", L"City",
                          L"A city, \"Porto, PT\" or a postcode; empty turns the weather off. Only the city (once) and its "
                          L"coordinates are sent to open-meteo.com.");
        ctls[c].boxWidth = 260;
        ctls[c].dependsOn = L"ShowWeather";
        row({ c }, kIcoPin);
        const int u = add(Kind::Combo, kWeatherPage, L"WeatherUnits", L"Units", L"");
        ctls[u].options = { { L"C", L"Celsius, km/h" }, { L"F", L"Fahrenheit, mph" } };
        ctls[u].dependsOn = L"ShowWeather";
        row({ u }, kIcoUnits);
    }
    // The weather line and the effects open the same way: a switch, and a chevron to a page of
    // their own (the effects' page has sections of its own, too many for a card that drops down).
    header(kWeatherPage, L"On the desktop");
    {
        const int s = add(Kind::Toggle, kWeatherPage, L"ShowWeather", L"Show the weather line",
                          L"Temperature and today's high and low, under the clock");
        const int ch = add(Kind::Chevron, kWeatherPage, L"", L"Weather line", L"", L"");
        ctls[ch].subPage = kSubWeatherLine;
        row({ s, ch }, kIcoCloud);
    }
    {
        const int e = add(Kind::Toggle, kWeatherPage, L"WeatherEffects", L"Weather effects",
                          L"Clouds, rain, snow, the sun and the moon over the wallpaper, below the clock and icons");
        const int ch = add(Kind::Chevron, kWeatherPage, L"", L"Weather effects", L"", L"");
        ctls[ch].subPage = kSubWeatherEffects;
        row({ e, ch }, kIcoWeatherFx);
    }
    inWindows(kWeatherPage, { { L"Time and language", L"Region format, for the default date and units", L"ms-settings:regionformatting" } });

    // Weather > Effects
    {
        const int P = kSubBase + kSubWeatherEffects;
        note(P, L"", kEffectsCity);
        row({ add(Kind::Toggle, P, L"WeatherEffects", L"Weather effects",
                  L"Clouds, rain, snow, the sun and the moon over the wallpaper, below the clock and icons") }, kIcoWeatherFx);
        const int f = add(Kind::Combo, P, L"WeatherEffectsForce", L"Effect", L"One effect instead of the real weather, until set back");
        ctls[f].options = { { L"", L"The real weather" }, { L"sun", L"Sun" }, { L"moon", L"Moon" }, { L"clouds-light", L"Light clouds" }, { L"clouds", L"Clouds" },
                            { L"clouds-heavy", L"Heavy clouds" }, { L"fog", L"Fog" }, { L"rain-light", L"Light rain" },
                            { L"rain", L"Rain" }, { L"rain-heavy", L"Heavy rain" }, { L"sleet", L"Freezing rain" },
                            { L"thunder", L"Thunderstorm" }, { L"hail", L"Hail" }, { L"snow-light", L"Light snow" }, { L"snow", L"Snow" },
                            { L"snow-heavy", L"Heavy snow" } };
        ctls[f].dependsOn = L"WeatherEffects";
        row({ f }, 0xE794);
        note(P, L"", kEffectForced);
        header(P, L"Appearance");
        const int y = add(Kind::Combo, P, L"WeatherEffectsStyle", L"Style", L"Soft shapes, or flat ones cut out of paper");
        ctls[y].options = { { L"smooth", L"Smooth" }, { L"paper", L"Paper" } };
        ctls[y].dependsOn = L"WeatherEffects";
        row({ y }, 0xE790);
        const int o = slider(P, L"WeatherEffectsOpacity", L"Effects opacity", L"How visible the effects are", 0, 100, 1, 10, L" %");
        ctls[o].dependsOn = L"WeatherEffects";
        row({ o }, kIcoOpacity);
        const int n = add(Kind::Toggle, P, L"WeatherEffectsSun", L"Sun and moon",
                          L"A sun on clear days; the moon in its real phase, and stars, on clear nights");
        ctls[n].dependsOn = L"WeatherEffects";
        row({ n }, 0xE706);
        const int l = add(Kind::Toggle, P, L"WeatherEffectsLightning", L"Lightning",
                          L"Now and then during thunderstorms: a soft glow in the sky, or a bolt in the Paper style");
        ctls[l].dependsOn = L"WeatherEffects";
        row({ l }, kIcoLightning);
        const int t = slider(P, L"WeatherEffectsLightningEvery", L"Time between flashes", L"On average, during thunderstorms", 6, 60, 1, 6, L" s");
        ctls[t].dependsOn = L"WeatherEffectsLightning";
        row({ t }, 0xE916);
        header(P, L"Pausing");
        expander(P, {}, 0xE769, L"-", L"When effects pause", L"Battery and Remote Desktop");
        para(P, L"Effects pause while any of these is true: a maximised or full-screen app on that monitor; a screensaver; "
                L"on battery; Energy Saver or battery saver; Windows animations turned off; a Remote Desktop session; "
                L"displays off or the PC locked. They resume on their own when the cause goes away.");
        row({ add(Kind::Toggle, P, L"WeatherEffectsOnBattery", L"Run on battery", L"Effects pause on battery unless this is on") });
        row({ add(Kind::Toggle, P, L"WeatherEffectsOverRemote", L"Run over Remote Desktop",
                  L"Effects pause in a remote session unless this is on; every frame crosses the network") });
        inWindows(P, { { L"Animation effects", L"Windows' own switch, under Accessibility \u203A Visual effects", L"ms-settings:easeofaccess-visualeffects" },
                       { L"Power and battery", L"Energy Saver and battery saver", L"ms-settings:powersleep" } });
    }

    // Weather > Weather line
    {
        const int P = kSubBase + kSubWeatherLine;
        row({ add(Kind::Toggle, P, L"ShowWeather", L"Show the weather line", L"The temperature now, under the clock") }, kIcoCloud);
        const int hl = add(Kind::Toggle, P, L"HighLow", L"High and low", L"Today's highest and lowest temperature");
        ctls[hl].dependsOn = L"ShowWeather";
        row({ hl }, 0xE8CB);
        const int r = slider(P, L"RainThreshold", L"Chance of rain", L"Shown when it reaches this within the next hours",
                             0, 100, 5, 10, L" %");
        ctls[r].dependsOn = L"ShowWeather";
        row({ r }, 0xE753);
        expander(P, {}, 0xE9CA, L"-", L"Extras");
        para(P, L"Each is shown only when it matters.");
        const struct { const wchar_t *key, *label, *desc; } kExtras[] = {
            { L"FeelsLike", L"Feels like", L"When the apparent temperature is a few degrees off" },
            { L"Wind", L"Wind", L"Strong wind, with the direction it blows from" },
            { L"UV", L"UV index", L"When it is high" },
            { L"AirQuality", L"Air quality", L"From \u201Cpoor\u201D" },
            { L"SunTimes", L"Sunrise and sunset", L"When the next one is a few hours away" },
        };
        for (auto& e : kExtras) {
            const int i = add(Kind::Toggle, P, e.key, e.label, e.desc);
            ctls[i].dependsOn = L"ShowWeather";
            row({ i });
        }
    }

    // Now playing
    {
        const int np = add(Kind::Toggle, kPlayingPage, L"NowPlaying", L"Show what's playing", L"From Windows' media controls");
        expander(kPlayingPage, { np }, 0xE8D6, L"");
        const int t = add(Kind::Combo, kPlayingPage, L"NowPlayingText", L"What it shows", L"");
        ctls[t].options = { { L"title-artist", L"Song, then artist" }, { L"artist-title", L"Artist, then song" }, { L"title", L"Song only" }, { L"artist", L"Artist only" } };
        ctls[t].dependsOn = L"NowPlaying";
        row({ t });
        const int w = slider(kPlayingPage, L"NowPlayingMaxWidth", L"Maximum width", L"% of the time's width; a longer line ends in \u201C\u2026\u201D",
                             100, 500, 10, 50, L" %");
        ctls[w].dependsOn = L"NowPlaying";
        row({ w });
        const int a = add(Kind::Edit, kPlayingPage, L"NowPlayingApps", L"Apps",
                          L"Part of each app's name, comma separated. Add chrome, msedge or firefox for browsers, or "
                          L"\u201Call\u201D for every app.");
        ctls[a].boxWidth = 300;
        ctls[a].dependsOn = L"NowPlaying";
        const int d = add(Kind::Button, kPlayingPage, L"", L"Default", L"The usual music apps", L"");
        ctls[d].action = kAppsDefault;
        ctls[d].appWide = true;
        ctls[d].dependsOn = L"NowPlaying";
        row({ a, d });
        const int l = slider(kPlayingPage, L"NowPlayingLinger", L"Stays after pausing", L"Dimmed while paused, then it fades out",
                             0, 600, 5, 60, L" s");
        ctls[l].dependsOn = L"NowPlaying";
        row({ l });
        endExp();
    }

    // Screensaver: Overlook.scr shows the clock like the desktop one, per monitor
    {
        { Item it; it.noteKind = kPreview; PG(kSaverPage).items.push_back(it); }
        {
            // The row's label is its note (never shown on its own); an error from the copy replaces the note.
            Item it;
            const int t = add(Kind::Link, -3, L"", L"Windows screensaver", L"", L"");
            ctls[t].visible = false;
            ctls[t].action = kSaverNote;
            const int u = add(Kind::Button, kSaverPage, L"", L"Use as screensaver\u2026", L"", L"");
            ctls[u].action = kUseSaver;
            it.ctls = { t, u };
            it.icon = 0xE786;
            place(kSaverPage, it);
        }
        header(kSaverPage, L"Look");
        const int b = add(Kind::Combo, kSaverPage, L"ScreensaverBackground", L"Background", L"What the screensaver shows behind the clock");
        ctls[b].options = { { L"black", L"Black" }, { L"wallpaper", L"Wallpaper" } };
        expander(kSaverPage, { b }, 0xE8B9, L"");
        const int d = slider(kSaverPage, L"ScreensaverWallpaperDim", L"Wallpaper dimming", L"How much the wallpaper is darkened", 0, 90, 1, 10, L" %");
        ctls[d].dependsOn = L"ScreensaverBackground=wallpaper";
        row({ d });
        endExp();
        const int p = add(Kind::Combo, kSaverPage, L"ScreensaverPosition", L"Position",
                          L"A place of its own, or the desktop clock's");
        ctls[p].options = { { L"desktop", L"As on the desktop" } };
        ctls[p].options.insert(ctls[p].options.end(), std::begin(kPlaces), std::end(kPlaces));
        row({ p }, kIcoPosition);
        const int m = add(Kind::Combo, kSaverPage, L"ScreensaverDrift", L"Movement",
                          L"");
        ctls[m].options = { { L"both", L"Up, down and sideways" }, { L"vertical", L"Up and down" }, { L"off", L"Still" } };
        expander(kSaverPage, { m }, 0xE7C2, L"-");
        row({ slider(kSaverPage, L"ScreensaverDriftMinutes", L"Move every", L"Each move is at most about 1% of the screen",
                     1, 60, 1, 5, L" min") });
        endExp();
        row({ add(Kind::Toggle, kSaverPage, L"ScreensaverHiddenMonitors", L"Clock on hidden monitors",
                  L"Monitors whose desktop clock is hidden show it here too; off leaves them black") }, 0xE7F4);
    }
    inWindows(kSaverPage, { { L"Screen saver settings", L"Wait time, and showing the sign-in screen on resume", SystemExe(L"control.exe"), L"desk.cpl,,@screensaver" },
                            { L"Lock screen", L"Windows' own lock-screen picture", L"ms-settings:lockscreen" },
                            { L"Power", L"When the screen turns off and the PC sleeps", L"ms-settings:powersleep" } });

    // General: the clocks (their rows come from BuildMonitorRows), startup, updates, the log, and starting over
    header(kGeneralPage, L"Profiles");
    {
        const int p = add(Kind::Combo, kGeneralPage, L"", L"Profile", L"Changes you make are saved in the profile in use", L"");
        ctls[p].action = kProfile;
        expander(kGeneralPage, { p }, 0xE8F1, L"-");
        para(kGeneralPage, L"A profile holds the settings on the pages above the line, for every monitor. General stays as it is when you switch.");
        const int n = add(Kind::Edit, kGeneralPage, L"", L"Name", L"", L"");
        ctls[n].action = kProfileName;
        ctls[n].boxWidth = 200;
        row({ n });
        auto button = [&](const wchar_t* label, const wchar_t* desc, const wchar_t* text, Action a) {
            Item it;
            const int t = add(Kind::Link, -3, L"", label, desc, L"");   // the row's label
            ctls[t].visible = false;
            const int b = add(Kind::Button, kGeneralPage, L"", text, desc, L"");
            ctls[b].action = a;
            it.ctls = { t, b };
            place(kGeneralPage, it);
        };
        button(L"New profile", L"Starts as a copy of the one in use", L"New profile", kNewProfile);
        button(L"Delete this profile", L"Goes to the Recycle Bin, and the next profile is used", L"Delete", kDeleteProfile);
        endExp();
    }
    header(kGeneralPage, L"Show the clock on");
    note(kGeneralPage, L"", kMonitorSpec);
    header(kGeneralPage, L"Overlook");
    row({ add(Kind::Toggle, kGeneralPage, L"StartWithWindows", L"Start with Windows", L"") }, 0xE7E8);
    {
        const int a = add(Kind::Toggle, kGeneralPage, L"CheckForUpdates", L"Check for updates automatically",
                          L"");   // (its line is the status, as the row's inside: UpdateSummaries)
        expander(kGeneralPage, { a }, 0xE895, L"update");
        para(kGeneralPage, L"Once a day, asks GitHub (api.github.com) for the latest release. Nothing about you or this PC "
                           L"is sent, and nothing is installed.");
        Item it;
        const int s = add(Kind::Link, -3, L"", L"Updates", L"", L"");   // the row's label; its line is the status
        ctls[s].visible = false;
        ctls[s].action = kUpdateStatus;
        const int n = add(Kind::Link, kGeneralPage, L"", L"What\u2019s new", L"", L"");
        ctls[n].action = kWhatsNew;
        const int g = add(Kind::Button, kGeneralPage, L"", L"Get the latest release", L"", L"");
        ctls[g].action = kGetUpdate;
        const int c = add(Kind::Button, kGeneralPage, L"", L"Check for updates", L"", L"");
        ctls[c].action = kCheckUpdates;
        it.ctls = { s, n, g, c };
        place(kGeneralPage, it);
    }
    {
        // The offered zip's SHA-256 as GitHub reports it, to check the download (Get-FileHash). The row
        // only shows while an update is offered and GitHub gave one (Layout skips it otherwise).
        Item it;
        const int d = add(Kind::Link, -3, L"", L"SHA-256 of Overlook.zip", L"", L"");   // the row's label; its line is the hash
        ctls[d].visible = false;
        ctls[d].action = kZipDigest;
        const int k = add(Kind::Link, kGeneralPage, L"", kCopyText, L"", L"");
        ctls[k].action = kCopyDigest;
        ctls[k].visible = false;
        it.ctls = { d, k };
        place(kGeneralPage, it);
    }
    g_updateText.clear();
    header(kGeneralPage, L"Troubleshooting");
    {
        const int l = add(Kind::Toggle, kGeneralPage, L"Log", L"Diagnostic log", L"Write Overlook.log in the settings folder, for bug reports");
        expander(kGeneralPage, { l }, 0xE9F9, L"");
        const int p = add(Kind::Toggle, kGeneralPage, L"LogPrivate", L"Include private details",
                          L"Wallpaper names, track titles and the weather place; off: masked in the log");
        ctls[p].dependsOn = L"Log";
        row({ p });
    }
    endExp();
    auto link = [&](int page, const wchar_t* label, const wchar_t* desc, const wchar_t* text, Action a,
                    const std::wstring& url, wchar_t icon = 0) {
        const int i = add(Kind::Link, page, L"", text, L"", L"");
        ctls[i].action = a;
        ctls[i].url = url;
        Item it;
        const int t = add(Kind::Link, -3, L"", label, desc, L"");   // the row's label (never shown on its own)
        ctls[t].visible = false;
        it.ctls = { t, i };
        it.icon = icon;
        place(page, it);
        return i;
    };
    {
        const std::wstring dataDir = shot_ ? L"C:\\Tools\\Overlook" : DataDir();   // (--settings-shot shows a made-up path)
        const int f = link(kGeneralPage, L"Settings and logs", dataDir.c_str(), L"Open folder", kOpenFolder, L"", 0xE8B7);
        ctls[f].desc = dataDir;   // the row's path, for UI Automation (the label above it isn't in the tree)
        if (!shot_ && SettingsMovedToAppData()) {
            static const wchar_t kMoved[] =
                L"Overlook\u2019s own folder can\u2019t be written, so its settings and log are here. Change them in this "
                L"window or in this folder\u2019s Overlook.ini; one beside Overlook.exe is only copied here the first time.";
            note(kGeneralPage, kMoved, kStatic);
            ctls[f].desc += std::wstring(L". ") + kMoved;   // notes aren't in the UI Automation tree
        }
    }
    {
        // Restore default settings: its button opens the question under it, answered by the two buttons there.
        Item it;
        const int t = add(Kind::Link, -3, L"", L"Restore default settings", L"", L"");   // the row's label; its line is what was done
        ctls[t].visible = false;
        ctls[t].action = kRestoreNote;
        const int b = add(Kind::Button, kGeneralPage, L"", L"Restore\u2026", L"", L"");
        ctls[b].action = kRestore;
        ctls[b].exp = ++expSeq;
        it.ctls = { t, b };
        it.icon = 0xE777;
        it.expId = expSeq;
        it.openWhen = L"-";
        PG(kGeneralPage).items.push_back(it);
        curExp = expSeq;
        para(kGeneralPage, L"This puts every setting back, on every monitor. The weather city is cleared, Start with Windows is turned "
                           L"off and hidden clocks come back. Your settings now are kept as a profile called \u201CBefore restore\u201D, "
                           L"except those on this page: only Undo changes brings them back. Other profiles aren\u2019t touched.");
        Item q;
        const int w = add(Kind::Link, -3, L"", L"Are you sure?", L"", L"");
        ctls[w].visible = false;
        const int y = add(Kind::Button, kGeneralPage, L"", L"Restore defaults", L"", L"");
        ctls[y].action = kRestoreYes;
        const int n = add(Kind::Button, kGeneralPage, L"", L"Cancel", L"", L"");
        ctls[n].action = kRestoreNo;
        q.ctls = { w, y, n };
        place(kGeneralPage, q);
        endExp();
    }
    inWindows(kGeneralPage, { { L"Display", L"Resolution, scale and arrangement", L"ms-settings:display" } });

    // About
    note(kAboutPage, L"", kAbout);
    linkCard(kAboutPage, L"Source code", L"Free and open source, MIT licence", 0xE943, repo);
    linkCard(kAboutPage, L"Report a problem", L"Or suggest an idea", 0xE90A, repo + L"/issues/new/choose");
    header(kAboutPage, L"Credits");
    linkCard(kAboutPage, L"Weather", L"Data by Open-Meteo.com, CC BY 4.0", 0xE753, L"https://open-meteo.com");
    linkCard(kAboutPage, L"Font", L"Inter Display by Rasmus Andersson, SIL Open Font License 1.1", 0xE8D2, L"https://rsms.me/inter/");
    footer(kAboutPage);   // the reference for every setting: on About only, not under every page

    // Debug (kDebugPage): hidden test settings for the clock and the weather effects. Every key is app-wide and
    // only read while DebugMode=1, so leftovers do nothing once debug mode is off.
    {
        const int d = kDebugPage;
        note(d, L"Test settings for the clock and its weather effects. They stay in Overlook.ini but do nothing once "
                L"debug mode is off.", kStatic);
        auto toggle = [&](const wchar_t* key, const wchar_t* label, const wchar_t* desc, wchar_t icon) {
            const int i = add(Kind::Toggle, d, key, label, desc);
            row({ i }, icon);
            return i;
        };
        toggle(L"DebugMode", L"Debug mode", L"Ctrl+Shift+D anywhere in this window turns it on or off", 0xEBE8);
        header(d, L"Clock");
        {
            const int on = add(Kind::Toggle, d, L"DebugTimeOn", L"Fixed time",
                               L"The desktop clocks stand still at the time below, with the sky and night dimming of that hour");
            expander(d, { on }, 0xE121, L"");
            const int t = add(Kind::Edit, d, L"DebugTime", L"Time", L"24-hour, such as 09:59");
            ctls[t].boxWidth = 104;
            ctls[t].dependsOn = L"DebugTimeOn";
            row({ t });
            endExp();
            Item it;
            const int l = add(Kind::Link, -3, L"", L"Play the number change",
                              L"The last digit, or 09:59 to 10:00, with the transition set on the Clock page", L"");   // the row's label
            ctls[l].visible = false;
            const int one = add(Kind::Button, d, L"", L"One digit", L"", L"");
            ctls[one].action = kPlayOne;
            const int all = add(Kind::Button, d, L"", L"All four", L"", L"");
            ctls[all].action = kPlayAll;
            it.ctls = { l, one, all };
            it.icon = 0xE768;
            place(d, it);
        }
        toggle(L"DebugWeatherLine", L"Full weather line",
               L"Made-up weather with every extra you have on, as many as fit. The icon follows Simulate weather", 0xE753);
        header(d, L"Effects");
        toggle(L"DebugEffectsEverywhere", L"Effects on every monitor", L"Treats Weather effects as on for every clock", 0xE7F4);
        const int w = add(Kind::Combo, d, L"DebugWeatherCode", L"Simulate weather",
                          L"Goes through the same mapping as the real weather, and wins over Weather \u203A Effects \u203A Effect");
        ctls[w].boxWidth = 260;
        ctls[w].options.push_back({ L"", L"The real weather" });
        static const struct { const wchar_t *code, *name; } kCodes[] = {
            { L"0", L"Clear sky" }, { L"1", L"Mainly clear" }, { L"2", L"Partly cloudy" }, { L"3", L"Overcast" },
            { L"45", L"Fog" }, { L"48", L"Rime fog" }, { L"51", L"Light drizzle" }, { L"53", L"Drizzle" },
            { L"55", L"Dense drizzle" }, { L"56", L"Light freezing drizzle" }, { L"57", L"Freezing drizzle" },
            { L"61", L"Light rain" }, { L"63", L"Rain" }, { L"65", L"Heavy rain" }, { L"66", L"Light freezing rain" },
            { L"67", L"Freezing rain" }, { L"71", L"Light snow" }, { L"73", L"Snow" }, { L"75", L"Heavy snow" },
            { L"77", L"Snow grains" }, { L"80", L"Light showers" }, { L"81", L"Showers" }, { L"82", L"Violent showers" },
            { L"85", L"Snow showers" }, { L"86", L"Heavy snow showers" }, { L"95", L"Thunderstorm" },
            { L"96", L"Thunderstorm, hail" }, { L"99", L"Thunderstorm, heavy hail" },
        };
        for (auto& k : kCodes) ctls[w].options.push_back({ k.code, std::wstring(k.code) + L" " + k.name });
        row({ w }, 0xE753);
        note(d, L"", kDebugForced);
        {
            const int on = add(Kind::Toggle, d, L"DebugWindOn", L"Override wind", L"Uses the wind below instead of the real one");
            expander(d, { on }, 0xE8AB, L"");
            const int s = slider(d, L"DebugWind", L"Wind", L"Positive blows toward the right of the screen",
                                 -60, 60, 5, 20, L" km/h");
            ctls[s].dependsOn = L"DebugWindOn";
            row({ s });
        }
        {
            const int on = add(Kind::Toggle, d, L"DebugDensityOn", L"Override amount", L"Scales how much of the effect there is");
            expander(d, { on }, 0xE9E9, L"");
            const int s = slider(d, L"DebugDensity", L"Amount", L"% of the usual amount for the weather",
                                 25, 200, 5, 25, L" %");
            ctls[s].dependsOn = L"DebugDensityOn";
            row({ s });
        }
        endExp();
        toggle(L"DebugNight", L"Pretend it's night", L"Draws the effects as they look at night", 0xE708);
        {
            const int m = add(Kind::Combo, d, L"DebugMoonPhase", L"Moon phase",
                              L"Seen with the Moon effect, or with a clear sky at night");
            ctls[m].options = { { L"", L"The real one" }, { L"0", L"New moon" }, { L"1", L"Waxing crescent" }, { L"2", L"First quarter" },
                                { L"3", L"Waxing gibbous" }, { L"4", L"Full moon" }, { L"5", L"Waning gibbous" },
                                { L"6", L"Last quarter" }, { L"7", L"Waning crescent" } };
            row({ m }, 0xE708);
        }
        toggle(L"DebugIgnorePauses", L"Ignore pauses",
               L"Keep running when covered, on battery or with animations off", 0xE7BA);
        header(d, L"Feedback");
        copyLink_ = actionCard(d, L"Copy report", L"Copies what the effects are doing, for a GitHub issue", 0xE8C8, kCopyReport);
        actionCard(d, L"Log file", L"Turn on Diagnostic log on the General page, then attach Overlook.log", 0xE8A5, kOpenLog);
    }
}

std::vector<SettingsBinding> Window::Bindings() {
    BuildControls();
    // As it would be with a monitor chosen under "Settings for", every toggle on (so no row is greyed
    // by the toggle it depends on): which controls can be changed there.
    for (Ctl& c : ctls) if (c.kind == Kind::Toggle) c.value = L"1";
    for (const Ctl& c : ctls) {   // "!Hour24": wants that toggle off; "Key=value": that choice
        if (!c.dependsOn.empty() && c.dependsOn[0] == L'!')
            for (Ctl& t : ctls) if (t.kind == Kind::Toggle && t.key == c.dependsOn.substr(1)) t.value = L"0";
        const size_t eq = c.dependsOn.find(L'=');
        if (eq != std::wstring::npos)
            for (Ctl& t : ctls) if (t.kind == Kind::Combo && t.key == c.dependsOn.substr(0, eq)) t.value = c.dependsOn.substr(eq + 1);
    }
    scopes_ = { { L"All monitors", -1, L"Clock", true }, { L"Test monitor", -1, L"Monitor test", false } };
    scope_ = 1;
    UpdateEnabled();
    std::vector<SettingsBinding> out;
    for (const Ctl& c : ctls) {
        if (c.key.empty()) continue;
        SettingsBinding b{ c.key, c.defValue, c.appWide, c.kind == Kind::Slider, c.lo, c.hi, c.enabled };
        const std::wstring dep = c.dependsOn.empty() || c.dependsOn[0] != L'!' ? c.dependsOn : c.dependsOn.substr(1);
        for (const Ctl& t : ctls) if (!dep.empty() && t.kind == Kind::Toggle && t.key == dep) b.sharedDependency = t.appWide;
        out.push_back(b);
    }
    // Then with every toggle off under "All monitors", as with Show the weather line off in [Clock]
    // (a [Monitor ...] section may still turn it on and use the shared City).
    for (Ctl& c : ctls) if (c.kind == Kind::Toggle) c.value = L"0";
    scope_ = 0;
    UpdateEnabled();
    size_t k = 0;
    for (const Ctl& c : ctls) if (!c.key.empty()) out[k++].editableTogglesOff = c.enabled;
    return out;
}

// One on/off row per monitor of the Monitor= set, after the "Clocks" header and its note. Rows
// of monitors that went away stay in ctls (ids must stay unique) but are hidden for good.
void Window::BuildMonitorRows() {
    Page& p = pages_[kGeneralPage];
    for (auto& c : ctls) if (!c.monitorId.empty()) { c.visible = false; c.page = -2; }
    p.items.erase(std::remove_if(p.items.begin(), p.items.end(), [&](const Item& it) {
        return !it.ctls.empty() && ctls[it.ctls[0]].page == -2; }), p.items.end());
    size_t at = 0;   // after the note under their header
    while (at < p.items.size() && p.items[at].noteKind != kMonitorSpec) ++at;
    ++at;
    int nextId = 0;
    for (auto& c : ctls) nextId = std::max(nextId, c.id);
    for (auto& m : monitors_) {
        Ctl c;
        c.id = ++nextId;
        c.kind = Kind::Toggle;
        c.page = kGeneralPage;
        c.appWide = true;
        c.monitorId = m.id;
        wchar_t label[300];
        swprintf_s(label, L"%s  (%ld×%ld)", m.mon.name.empty() ? m.mon.device.c_str() : m.mon.name.c_str(),
                   m.mon.rc.right - m.mon.rc.left, m.mon.rc.bottom - m.mon.rc.top);
        c.label = label;
        c.defValue = L"1";
        ctls.push_back(c);
        Item it;
        it.ctls.push_back((int)ctls.size() - 1);
        it.icon = kIcoMonitor;
        p.items.insert(p.items.begin() + (ptrdiff_t)at++, it);
    }
}

// "All monitors", then each monitor of the Monitor= set, then [Monitor ...] sections that match none.
void Window::BuildScopes() {
    const std::wstring was = scope_ < (int)scopes_.size() ? scopes_[scope_].section : L"Clock";
    scopes_.clear();
    scopes_.push_back({ L"All monitors", -1, L"Clock", true });
    std::vector<bool> used;
    std::vector<std::wstring> specs;
    for (auto& s : doc_.Sections())
        if (s.size() > 8 && _wcsnicmp(s.c_str(), L"Monitor ", 8) == 0) specs.push_back(s);
    used.assign(specs.size(), false);
    for (size_t k = 0; k < monitors_.size(); ++k) {
        const SettingsMonitor& m = monitors_[k];
        Scope sc;
        sc.mon = (int)k;
        sc.label = (m.mon.name.empty() ? m.mon.device : m.mon.name) + (m.mon.primary ? L" (primary)" : L"");
        for (size_t j = 0; j < specs.size(); ++j) {
            const int f = FindMonitor(allMons_, specs[j].substr(8));
            if (f >= 0 && allMons_[f].handle == m.mon.handle) { sc.section = specs[j]; used[j] = true; }   // later ones win
        }
        sc.exists = !sc.section.empty();
        if (!sc.exists) sc.section = L"Monitor " + (m.mon.primary ? std::wstring(L"primary") : m.id);
        scopes_.push_back(sc);
    }
    for (size_t j = 0; j < specs.size(); ++j)
        if (!used[j]) scopes_.push_back({ specs[j].substr(8) + L" (not connected)", -1, specs[j], true });
    scope_ = 0;
    for (size_t s = 0; s < scopes_.size(); ++s)
        if (_wcsicmp(scopes_[s].section.c_str(), was.c_str()) == 0) scope_ = (int)s;
    Ctl& c = ctls[0];
    bool changed = c.options.size() != scopes_.size();
    for (size_t s = 0; !changed && s < scopes_.size(); ++s) changed = c.options[s].label != scopes_[s].label;
    if (changed && popup_.ctl == 0) popup_.ctl = -1;   // its open list is out of date
    c.options.clear();
    for (size_t s = 0; s < scopes_.size(); ++s) c.options.push_back({ std::to_wstring(s), scopes_[s].label });
    c.value = std::to_wstring(scope_);
}

// The value a control shows: [Clock], then (in a monitor scope) every [Monitor ...] section that
// matches the monitor, later ones winning, as the clock itself reads them.
std::wstring Window::Effective(const Ctl& c, bool* overridden) const {
    std::wstring v;
    if (!doc_.Get(L"Clock", c.key, v)) v = c.defValue;
    if (overridden) *overridden = false;
    if (c.appWide || scope_ == 0) return v;
    const Scope& s = scopes_[scope_];
    for (auto& sec : doc_.Sections()) {
        if (sec.size() <= 8 || _wcsnicmp(sec.c_str(), L"Monitor ", 8) != 0) continue;
        bool match = _wcsicmp(sec.c_str(), s.section.c_str()) == 0;
        if (!match && s.mon >= 0) {
            const int f = FindMonitor(allMons_, sec.substr(8));
            match = f >= 0 && allMons_[f].handle == monitors_[s.mon].mon.handle;
        }
        std::wstring x;
        // An empty number or switch in a monitor's section is skipped, as the clock skips it.
        if (match && doc_.Get(sec, c.key, x) && !(Trim(x).empty() && (c.kind == Kind::Toggle || c.kind == Kind::Slider))) v = x;
    }
    if (overridden) *overridden = doc_.Has(s.section, c.key);
    return v;
}

void Window::ReadIni(IniDoc& d) {
    std::vector<char> raw;
    d.Load(iniPath_, &raw);
    if (d.Unread()) return;
    const std::wstring name = ProfileInUse(d, iniPath_);
    if (originalRead_ && name == profile_) return;
    if (originalRead_) before_[profile_] = { std::move(original_), changed_, raw };   // another profile came in, from here or the tray
    originalRead_ = true;
    profile_ = name;
    changed_ = false;
    if (const auto it = before_.find(name); it != before_.end()) {
        original_ = std::move(it->second.original);
        changed_ = it->second.changed;
        // What General changed meanwhile, in another profile, isn't this one's to undo.
        IniDoc was, left;
        if (!original_.empty() && was.LoadBytes(original_) && left.LoadBytes(it->second.left)) {
            CopyGeneral(d, was, &left);
            original_ = was.Bytes();
        }
        before_.erase(it);
        return;
    }
    original_ = std::move(raw);   // (empty: there was no file)
}

// The profiles there are now: true if the list is another one than before.
bool Window::ReadProfiles() {
    const std::wstring inUse = shot_ ? L"Default" : ProfileInUse(doc_, iniPath_);
    const auto names = shot_ ? std::vector<std::wstring>{ inUse, L"Evening", L"Work" } : ListProfiles(iniPath_, inUse);
    if (!shot_)   // one deleted in Explorer takes its Undo with it: a new one could get its name
        std::erase_if(before_, [&](const auto& b) { return !ProfileHasFile(iniPath_, b.first); });
    bool changed = false;
    for (size_t i = 0; i < ctls.size(); ++i) {
        Ctl& c = ctls[i];
        if (c.action == kProfile) {
            changed = c.options.size() != names.size();
            for (size_t k = 0; !changed && k < names.size(); ++k) changed = c.options[k].value != names[k];
            if (changed) {
                if (popup_.ctl == (int)i) popup_.ctl = -1;   // its open list is out of date
                c.options.clear();
                for (auto& n : names) c.options.push_back({ n, n });
            }
            c.value = inUse;
        }
        if (c.action == kProfileName) {
            if ((int)i != editing_) c.value = inUse;
            c.desc = nameNote_.empty() ? L"Type another to rename this profile" : nameNote_;
        }
    }
    return changed;
}

void Window::LoadValues() {
    // With a screen reader connected: remember the tree's shape, to tell it when rows came or went (a monitor
    // plugged in, the Debug page, a note appearing, an update offered...).
    const bool listen = UiaListening(*this);
    std::vector<long long> sigBefore;
    if (listen) sigBefore = UiaSig();
    const bool debugWas = debug_;
    if (!shot_) {   // (--settings-shot sets doc_ and allMons_ itself: made-up content)
        // A file another program has locked: the values stay as they were (the defaults, if it was locked when
        // the window opened) and the note says so, until the timer finds that it can be read.
        IniDoc now;
        ReadIni(now);
        if (!now.Unread()) {
            doc_ = std::move(now);
            if (iniUnread_) notSaved_ = false;   // whatever held it is gone
        }
        iniUnread_ = now.Unread();
        if (hwnd && iniUnread_) SetTimer(hwnd, TIMER_FILE, 1000, nullptr);
        else if (hwnd) KillTimer(hwnd, TIMER_FILE);
        allMons_ = EnumMonitors();
    }
    ReadProfiles();
    auto mons = host_.monitors ? host_.monitors() : std::vector<SettingsMonitor>();
    bool same = mons.size() == monitors_.size();
    for (size_t k = 0; same && k < mons.size(); ++k)
        same = mons[k].id == monitors_[k].id && mons[k].mon.handle == monitors_[k].mon.handle;
    monitors_ = std::move(mons);
    if (!same) BuildMonitorRows();
    BuildScopes();
    scopeName_ = scope_ > 0 ? scopes_[scope_].label : L"";
    if (scopeName_.size() > 10 && scopeName_.compare(scopeName_.size() - 10, 10, L" (primary)") == 0) scopeName_.resize(scopeName_.size() - 10);

    // Debug mode (DebugMode=1, also from an editor or Undo): the Debug page and the footer.
    std::wstring dm;
    debug_ = doc_.Get(L"Clock", L"DebugMode", dm) && ParseBool(Trim(dm), false);
    if (debugNav_ >= 0) ctls[debugNav_].visible = debug_;
    if (debugLabel_ >= 0) ctls[debugLabel_].visible = debug_;
    bool sayNote = false;
    if (fileNote_ >= 0) {
        const std::wstring note =
            iniUnread_ && !originalRead_ ? L"Overlook.ini can’t be read now, so these are the default settings, not yours, and changes "
                                           L"aren’t saved. Another program may have it open. Your settings show here as soon as it can be read."
            : iniUnread_ ? L"Overlook.ini can’t be read now, so changes aren’t saved. Another program may have it open."
            : notSaved_ ? L"The last change wasn’t saved, because Overlook.ini couldn’t be written. Another program may have it open, "
                          L"or it may be read-only." : L"";
        Ctl& c = ctls[fileNote_];
        sayNote = !note.empty() && note != c.label;
        c.label = note;
        c.visible = !note.empty();
    }
    if (!debug_ && page_ == kDebugPage) {   // turned off while on it: back to the first page
        if (popup_.ctl >= 0) popup_.ctl = -1;
        if (sliderPending_ && ctls[sliderCtl_].page == kDebugPage) { KillTimer(hwnd, TIMER_SLIDER); sliderPending_ = false; }
        const bool moveFocus = focus_ >= 0 && (focus_ == debugNav_ || ctls[focus_].page == kDebugPage);
        page_ = 0;
        scroll_ = 0;
        hot_ = pressed_ = -1;
        if (copyLink_ >= 0) ctls[copyLink_].label = RestLabel(ctls[copyLink_]);
        if (moveFocus) {
            for (size_t i = 0; i < ctls.size(); ++i)
                if (ctls[i].kind == Kind::NavItem && ctls[i].owner == 0) focus_ = (int)i;
            NotifyFocus();
        }
    }

    std::wstring hidden;
    doc_.Get(L"Clock", L"HiddenMonitors", hidden);
    const auto hiddenList = SplitSemi(hidden);
    std::wstring locale;
    for (size_t i = 0; i < ctls.size(); ++i) {
        Ctl& c = ctls[i];
        if ((int)i == drag_ || (sliderPending_ && (int)i == sliderCtl_) || (int)i == editing_) continue;
        if (!c.monitorId.empty()) {
            bool off = false;
            for (auto& h : hiddenList) off |= _wcsicmp(h.c_str(), c.monitorId.c_str()) == 0;
            c.value = off ? L"0" : L"1";
            c.desc.clear();
            for (auto& m : monitors_)
                if (m.id == c.monitorId) {
                    if (m.showOff) c.desc = L"Turned off with Show=0 in Overlook.ini";
                    else if (m.mon.primary) c.desc = L"Primary monitor";
                }
            continue;
        }
        if (c.key.empty()) continue;
        c.value = Effective(c, &c.overridden);
        FindOverrides(c);
        c.allText.clear();
        if (scope_ > 0 && !c.appWide) {   // for the strip under an overridden setting: what All monitors has
            std::wstring base;
            if (!doc_.Get(L"Clock", c.key, base)) base = c.defValue;
            c.allText = Display(c, Trim(base));
            if (c.key == L"WeatherUnits") c.allText = Display(c, !base.empty() && towupper(base[0]) == L'F' ? L"F" : L"C");
            if (c.key == L"Position") c.allText = Display(c, PlaceName(base));
            if (c.key == L"ScreensaverPosition") c.allText = Display(c, SaverPlace(Trim(base)));
        }
        if (c.key == L"WeatherUnits") c.value = !c.value.empty() && towupper(c.value[0]) == L'F' ? L"F" : L"C";
        if (c.key == L"Position") c.value = PlaceName(c.value);
        if (c.key == L"ScreensaverPosition") c.value = SaverPlace(Trim(c.value));
        if (c.key == L"Color") c.value = NormalColor(c.value).empty() ? c.defValue : NormalColor(c.value);
        if (c.key == L"DateLocale") locale = c.value;
    }
    for (auto& c : ctls) {
        if (c.key == L"DateFormat") {
            for (auto& o : c.options) o.label = DateSample(o.value, locale);
            const std::wstring sample = DateSample(editing_ >= 0 && &ctls[editing_] == &c ? editLive_ : c.value, locale);
            c.desc = sample.empty() ? L"Windows date picture: dddd weekday, MMMM month, d day, yyyy year" : L"Today: " + sample;
        }
        if (c.key == L"DateLocale") {
            const std::wstring name = LocaleName(editing_ >= 0 && &ctls[editing_] == &c ? editLive_ : c.value);
            c.desc = name.empty() ? L"Day and month names, e.g. en-GB or pt-PT" : name;
        }
    }
    // The update check's status line and buttons (the result of a check arrives as a reload).
    const UpdateStatus u = UpdateCurrent();
    const std::wstring status = UpdateStatusText(u);
    checking_ = u.state == UpdateState::Checking;
    int checkBtn = -1;
    const bool digest = u.newer && !u.latest.zipUrl.empty() && !u.latest.zipSha256.empty();
    for (size_t i = 0; i < ctls.size(); ++i) {
        Ctl& c = ctls[i];
        if (c.action == kUpdateStatus) c.desc = status;
        if (c.action == kGetUpdate || c.action == kWhatsNew) c.visible = u.newer;
        if (c.action == kGetUpdate) c.desc = u.latest.zipUrl.empty() ? L"Opens the release page" : L"Downloads Overlook.zip in your browser";
        if (c.action == kCheckUpdates) { c.desc = status; checkBtn = (int)i; }   // (UI Automation help text)
        if (c.action == kSaverNote || c.action == kUseSaver)   // (the button's help text is the same line)
            c.desc = saverError_.empty() ? L"Opens Screen Saver Settings with Overlook selected. Press OK there to confirm." : saverError_;
        if (c.action == kRestoreNote || c.action == kRestore) c.desc = restoreNote_.empty() ? L"Everything as on first install" : restoreNote_;
        if (c.action == kZipDigest) c.desc = digest ? u.latest.zipSha256 : L"";
        if (c.action == kCopyDigest) {
            if (c.visible != digest || c.desc != u.latest.zipSha256) c.label = RestLabel(c);   // a new hash: not "Copied"
            c.visible = digest;
            c.desc = u.latest.zipSha256;
        }
    }
    if (focus_ >= 0 && !ctls[focus_].visible && !ctls[focus_].collapsed) {   // its row went away (a monitor unplugged...): the page's nav item
        focus_ = -1;
        for (size_t i = 0; i < ctls.size(); ++i)
            if (ctls[i].kind == Kind::NavItem && ctls[i].owner == page_) focus_ = (int)i;
        NotifyFocus();
    }
    const bool announce = !g_updateText.empty() && g_updateText != status;
    g_updateText = status;
    UpdateEnabled();
    UpdateExpanders();
    UpdateSummaries();
    const bool focusMoved = ApplyCollapse();
    GlideKnobs();
    Layout();
    Invalidate();
    if (focusMoved) NotifyFocus();
    if (announce) UiaRaiseNotice(*this, checkBtn, status);
    if (listen && UiaSig() != sigBefore) {
        if (debug_ != debugWas) UiaRaiseStructure(*this, UiaNode::Tab);   // the Debug page came or went
        UiaRaiseStructure(*this, UiaNode::Root);
    }
    if (sayNote) UiaRaiseNotice(*this, fileNote_, ctls[fileNote_].label, L"OverlookIniFile");
}

void Window::UpdateEnabled() {
    std::vector<char> was;   // for a screen reader: which controls were greyed or woken
    if (UiaListening(*this)) for (auto& c : ctls) was.push_back(c.enabled);
    // All monitors: does any shown monitor turn this toggle on (or off, for "!Key"), or make this choice,
    // in its own [Monitor ...] section? Then the rows that depend on it still matter: that monitor inherits them.
    auto anyMonitor = [&](const Ctl& t, auto&& wanted) {
        std::wstring base;
        if (!doc_.Get(L"Clock", t.key, base) || Trim(base).empty()) base = t.defValue;
        for (auto& m : monitors_) {
            std::wstring v = base;
            for (auto& sec : doc_.Sections()) {
                if (sec.size() <= 8 || _wcsnicmp(sec.c_str(), L"Monitor ", 8) != 0) continue;
                const int f = FindMonitor(allMons_, sec.substr(8));
                std::wstring x;
                if (f >= 0 && allMons_[f].handle == m.mon.handle && doc_.Get(sec, t.key, x) && !Trim(x).empty()) v = x;
            }
            if (wanted(Trim(v))) return true;
        }
        return false;
    };
    std::wstring everywhere;   // Debug: Effects on every monitor turns Weather effects on for every clock
    const bool fxEverywhere = debug_ && doc_.Get(L"Clock", L"DebugEffectsEverywhere", everywhere) && ParseBool(Trim(everywhere), false);
    for (auto& c : ctls) {
        if (c.page == -2) continue;
        c.enabled = true;
        if (c.kind == Kind::Reset) {
            const Ctl& o = ctls[c.owner];
            c.visible = scope_ > 0 ? o.overridden : !o.elsewhere.empty();
            c.label = scope_ > 0 ? L"Reset" : L"Use for all";
            continue;
        }
        // App-wide controls stay editable for a monitor too: they always write [Clock] (Write), and
        // their subtitle says the value is shared (ShownDesc). One that depends on a per-monitor toggle
        // (City on Show the weather line) is never greyed by it, in any scope: a monitor may turn it on
        // ([Clock] off, [Monitor 2] on) and use the shared value.
        if (!c.dependsOn.empty()) {
            // "Key": while the toggle is on; "!Key": while off; "Key=value": while a choice has that value
            const bool invert = c.dependsOn[0] == L'!';
            std::wstring key = invert ? c.dependsOn.substr(1) : c.dependsOn;
            const size_t eq = key.find(L'=');
            const std::wstring want = eq == std::wstring::npos ? L"" : key.substr(eq + 1);
            if (eq != std::wstring::npos) key.erase(eq);
            for (size_t j = 0; j < ctls.size(); ++j) {
                if (ctls[j].key != key) continue;
                if (eq != std::wstring::npos) {
                    auto same = [&](const std::wstring& v) { return _wcsicmp((key == L"Position" ? PlaceName(v) : v).c_str(), want.c_str()) == 0; };
                    if (ctls[j].kind == Kind::Combo && !same(ctls[j].value) &&
                        !(scope_ == 0 && !ctls[j].appWide && anyMonitor(ctls[j], same))) c.enabled = false;
                    break;
                }
                if (ctls[j].kind == Kind::Toggle) {
                    if (c.appWide && !ctls[j].appWide) break;
                    bool on = ToggleOn((int)j) != invert;
                    if (!on && scope_ == 0 && !ctls[j].appWide)
                        on = anyMonitor(ctls[j], [&](const std::wstring& v) { return ParseBool(v, ParseBool(ctls[j].defValue, false)) != invert; });
                    if (!on && key == L"WeatherEffects" && fxEverywhere) on = true;
                    if (!on || (!c.appWide && !ctls[j].enabled)) c.enabled = false;   // (greyed itself: what it depends on is off)
                    break;
                }
            }
        }
        if (!c.monitorId.empty())
            for (auto& m : monitors_) if (m.id == c.monitorId && m.showOff) c.enabled = false;
        if (c.action == kUndo) c.enabled = changed_;
        if (c.action == kDeleteProfile)   // the only one stays
            for (auto& o : ctls) if (o.action == kProfile) c.enabled = o.options.size() > 1;
        if (c.action == kScope) {
            c.enabled = page_ < kGeneralPage;
            c.desc = c.enabled ? L"" : L"The settings on this page are the same on every monitor";   // (help text only)
        }
    }
    for (size_t i = 0; i < was.size() && i < ctls.size(); ++i)
        if ((was[i] != 0) != ctls[i].enabled) UiaRaiseEnabled(*this, (int)i, ctls[i].enabled);
}

int Window::ActivePage() const { return sub_ >= 0 ? kSubBase + sub_ : page_; }

// Headers the user hasn't touched follow the settings: open while what they control is on (or, for the
// ones with less used settings inside, closed: Item::openWhen). Once the user clicks a chevron the
// choice stays for as long as the window is open.
void Window::UpdateExpanders() {
    auto doPage = [&](Page& p) {
        for (auto& it : p.items) {
            if (!it.expId || it.expUser) continue;
            int main = -1;
            for (int i : it.ctls) if (ctls[i].kind != Kind::Reset && ctls[i].kind != Kind::Chevron) { main = i; break; }
            bool open = true;
            if (it.openWhen == L"-") open = false;
            else if (it.openWhen == L"update") open = UpdateCurrent().newer;   // there is something to get inside
            else if (main >= 0) {
                // Open while any row inside that depends on the main control is editable; with none, while a switch is on.
                bool any = false;
                open = false;
                for (auto& ch : p.items) {
                    if (ch.inExp != it.expId) continue;
                    for (int i : ch.ctls) {
                        const Ctl& c = ctls[i];
                        std::wstring dep = !c.dependsOn.empty() && c.dependsOn[0] == L'!' ? c.dependsOn.substr(1) : c.dependsOn;
                        const size_t eq = dep.find(L'=');
                        if (eq != std::wstring::npos) dep.erase(eq);
                        if (dep.empty() || dep != ctls[main].key) continue;
                        if (c.appWide && !ctls[main].appWide) continue;   // never greyed by it (UpdateEnabled), so it tells nothing
                        any = true;
                        open |= c.enabled;
                    }
                }
                if (!any) open = ctls[main].kind != Kind::Toggle || ToggleOn(main);
            }
            it.expanded = open;
        }
    };
    for (auto& p : pages_) doPage(p);
    for (auto& p : subs_) doPage(p);
}

// The line under a card's title that says how the settings inside it are set.
void Window::UpdateSummaries() {
    auto find = [&](const wchar_t* key) { for (size_t i = 0; i < ctls.size(); ++i) if (ctls[i].key == key) return (int)i; return 0; };
    auto text = [&](const wchar_t* key) { return ValueText(find(key)); };
    auto on = [&](const wchar_t* key) { return ToggleOn(find(key)); };
    ctls[find(L"Color")].desc = L"Used on dark wallpapers. Tint " + text(L"Tint") + (on(L"AutoContrast") ? L", auto-contrast on" : L", auto-contrast off");
    // What the wallpaper made of the small lines' opacity, as the live preview found it: else the slider seems to do nothing.
    const int raised = PreviewIsDesktop() ? prev_.linesAt : 0;
    ctls[find(L"Opacity")].desc = L"Weather and now playing at " + text(L"SecondaryOpacity") + L" of it" +
                                  (raised ? L", " + std::to_wstring(raised) + L" % here" : L"");
    ctls[find(L"SecondaryOpacity")].desc = raised ? L"Raised to " + std::to_wstring(raised) + L" % here, to be readable on this wallpaper"
                                                  : L"% of the clock's opacity, so the time stands out";
    ctls[find(L"Shadow")].desc = on(L"AdaptiveLegibility") ? L"A soft shadow for legibility, stronger on busy wallpapers" : L"A soft shadow for legibility";
    const bool still = _wcsicmp(ctls[find(L"ScreensaverDrift")].value.c_str(), L"off") == 0;
    ctls[find(L"ScreensaverDrift")].desc = still ? L"A slow drift would spare OLED screens" : L"A slow drift every " + text(L"ScreensaverDriftMinutes") + L" spares OLED screens";
    ctls[find(L"CheckForUpdates")].desc = UpdateStatusText(UpdateCurrent());
    std::wstring extras;
    static const struct { const wchar_t *key, *name; } kExtras[] = { { L"FeelsLike", L"feels like" }, { L"Wind", L"wind" },
        { L"UV", L"UV index" }, { L"AirQuality", L"air quality" }, { L"SunTimes", L"sunrise and sunset" } };
    for (auto& e : kExtras) if (on(e.key)) extras += (extras.empty() ? L"On: " : L", ") + std::wstring(e.name);
    Settings placed;
    placed.position = ctls[find(L"Position")].value;
    for (auto& c : ctls) {
        if (c.kind != Kind::Chevron) continue;
        if (c.label == L"Text size")
            c.desc = L"Time " + text(L"TimeSize") + L", date " + text(L"DateSize") + (PlaceOf(placed).corner ? L"; a corner scales them down" : L"");
        if (c.label == L"Extras") c.desc = extras.empty() ? L"All off" : extras;
    }
}

// The settings inside a closed card that a monitor has its own value for ("Tint, Auto-contrast"): the card says so,
// as their own rows can't. `lc` is the card's title control. "" for anything else, and once the card is open.
std::wstring Window::OwnInside(int lc) const {
    std::wstring names;
    if (ctls[lc].page < 0 && ctls[lc].page != -3) return names;
    for (auto* v : { &pages_, &subs_ })
        for (auto& p : *v)
            for (auto& h : p.items) {
                if (!h.expId || h.expanded || RowOwner(h) != lc) continue;
                for (auto& it : p.items) {
                    if (it.inExp != h.expId || it.ctls.empty()) continue;
                    const Ctl& c = ctls[RowOwner(it)];
                    if (scope_ > 0 ? c.overridden && !c.appWide : !c.elsewhere.empty()) names += (names.empty() ? L"" : L", ") + c.label;
                }
                return names;
            }
    return names;
}

// ---- settings that came with an update (newsettings.h). Each is marked beside its title until it has been used once,
// and so are the pages and closed cards that lead to one. New in a first install: nothing.

bool Window::IsNew(int i) const {
    return !new_.empty() && ctls[i].kind != Kind::Reset && ctls[i].page != -2 && new_.count(KeyOf(ctls[i])) > 0;
}

void Window::AddNew(const Page& p, int expId, std::vector<int>& out) const {
    for (auto& it : p.items) {
        if (expId && it.inExp != expId) continue;
        for (int i : it.ctls) {
            if (IsNew(i) && std::none_of(out.begin(), out.end(), [&](int o) { return KeyOf(ctls[o]) == KeyOf(ctls[i]); })) out.push_back(i);
            if (!expId && ctls[i].subPage >= 0) AddNew(subs_[ctls[i].subPage], 0, out);
        }
    }
}

std::vector<int> Window::NewInside(int i) const {
    std::vector<int> out;
    if (new_.empty()) return out;
    if (ctls[i].kind == Kind::NavItem) { AddNew(pages_[ctls[i].owner], 0, out); return out; }
    for (auto* v : { &pages_, &subs_ })
        for (auto& p : *v)
            for (auto& it : p.items) {
                int chev = -1;
                for (int k : it.ctls) if (ctls[k].kind == Kind::Chevron) chev = k;
                if (chev < 0 || (i != chev && i != RowOwner(it))) continue;
                if (ctls[chev].subPage >= 0) AddNew(subs_[ctls[chev].subPage], 0, out);
                else if (!it.expanded) AddNew(p, it.expId, out);
                return out;
            }
    return out;
}

int Window::NewMark(int i) const { return IsNew(i) ? -1 : (int)NewInside(i).size(); }

void Window::Used(const std::wstring& key) {
    if (!new_.erase(key)) return;
    NewSettingUsed(key);
    for (size_t i = 0; i < ctls.size(); ++i) if (KeyOf(ctls[i]) == key && ctls[i].kind != Kind::Reset) UiaRaiseStatus(*this, (int)i);
    NewChanged();
}

void Window::AllSeen() {
    new_.clear();
    NewSettingsAllSeen();
    NewChanged();
}

void Window::NewChanged() {
    const bool link = ctls[allSeen_].visible;
    Layout();
    if (link && !ctls[allSeen_].visible) {
        if (focus_ == allSeen_)
            for (size_t i = 0; i < ctls.size(); ++i)
                if (ctls[i].kind == Kind::NavItem && ctls[i].owner == page_) SetFocusCtl((int)i, kbdCues_);
        UiaRaiseStructure(*this, UiaNode::Pane);
    }
    for (size_t i = 0; i < ctls.size(); ++i)
        if (ctls[i].kind == Kind::NavItem && ctls[i].owner == page_) UiaRaiseStatus(*this, (int)i);
    Invalidate();
}

bool Window::IsExpanded(int expId) const {
    for (auto* v : { &pages_, &subs_ })
        for (auto& p : *v)
            for (auto& it : p.items) if (it.expId == expId) return it.expanded;
    return true;
}

// Rows inside a closed expander are skipped by layout, focus and UI Automation (Ctl::collapsed; their
// enabled and visible stay as they are). Focus that was on one moves to the header's chevron.
bool Window::ApplyCollapse() {
    auto doPage = [&](Page& p) {
        for (auto& it : p.items) {
            if (!it.inExp) continue;
            const bool coll = !IsExpanded(it.inExp);
            for (int i : it.ctls) ctls[i].collapsed = coll;
        }
    };
    for (auto& p : pages_) doPage(p);
    for (auto& p : subs_) doPage(p);
    bool moved = false;
    if (popup_.ctl >= 0 && ctls[popup_.ctl].collapsed) popup_.ctl = -1;
    if (editing_ >= 0 && ctls[editing_].collapsed) { editing_ = -1; if (edit_) ShowWindow(edit_, SW_HIDE); }
    if (hot_ >= 0 && hot_ < (int)ctls.size() && ctls[hot_].collapsed) hot_ = -1;
    if (focus_ >= 0 && ctls[focus_].collapsed) {
        const int group = ctls[focus_].inExp;
        for (size_t i = 0; i < ctls.size(); ++i)
            if ((ctls[i].kind == Kind::Chevron || ctls[i].action == kRestore) && ctls[i].exp == group) { focus_ = (int)i; moved = true; }
    }
    return moved;
}

// The user opens or closes an expander (chevron, Left/Right, UI Automation).
void Window::SetExpanded(int expId, bool open) {
    bool found = false;
    auto doPage = [&](Page& p) {
        for (auto& it : p.items)
            if (it.expId == expId) { found = true; it.expanded = open; it.expUser = true; }
    };
    for (auto& p : pages_) doPage(p);
    for (auto& p : subs_) doPage(p);
    if (!found) return;
    const bool moved = ApplyCollapse();
    Layout();
    Invalidate();
    if (moved) NotifyFocus();
    if (focus_ >= 0) EnsureVisible(focus_);
    UiaRaiseExpanded(*this, expId, open);
}

// Weather > Effects and the like: a page inside a page. The nav keeps the parent selected.
void Window::OpenSub(int k, int opener) {
    if (k < 0 || k >= (int)subs_.size() || sub_ == k) return;
    EndEdit(true);
    ClosePopup(false);
    if (sliderPending_) CommitSlider();
    subOpener_ = opener;
    savedScroll_ = scroll_;
    sub_ = k;
    scroll_ = 0;
    hot_ = pressed_ = -1;
    ctls[crumb_].label = pages_[page_].name;
    ctls[crumb_].visible = true;
    Layout();
    int first = -1;   // the first control to land on in the new page
    for (int i : FocusOrder()) if (ctls[i].page >= 0) { first = i; break; }
    if (first >= 0) SetFocusCtl(first, false);
    StartPageAnim(kDrillSlide, 0);
    Invalidate();
    UiaRaiseStructure(*this, UiaNode::Pane);
    UiaRaiseFocus(*this, focus_);
}

// Back: the breadcrumb, Alt+Left, Backspace, the mouse's Back button and Esc. Focus returns to the card that
// opened the sub-page.
void Window::CloseSub(bool focusOpener) {
    if (sub_ < 0) return;
    EndEdit(true);
    ClosePopup(false);
    if (sliderPending_) CommitSlider();
    sub_ = -1;
    ctls[crumb_].visible = false;
    ctls[crumb_].box = {};
    hot_ = pressed_ = -1;
    scroll_ = savedScroll_;
    Layout();
    const bool onSub = focus_ >= 0 && (ctls[focus_].page >= kSubBase || focus_ == crumb_);
    if (focusOpener && subOpener_ >= 0 && Shown(ctls[subOpener_])) SetFocusCtl(subOpener_, false);
    else if (onSub)   // the page's nav item
        for (size_t i = 0; i < ctls.size(); ++i)
            if (ctls[i].kind == Kind::NavItem && ctls[i].owner == page_) focus_ = (int)i;
    subOpener_ = -1;
    StartPageAnim(-kDrillSlide, 0);
    Invalidate();
    if (hwnd) { UiaRaiseStructure(*this, UiaNode::Pane); UiaRaiseFocus(*this, focus_); }
}

// Page transitions, as in Windows' own Settings: the title changes at once, and the new page's content slides
// in and fades in, easing to a stop. Into a sub-page it comes from the right, back out from the left, and a
// page picked in the left pane rises a little. Off with Windows' "Animation effects" setting.
void Window::StartPageAnim(float dx, float dy) {
    if (shot_ || !hwnd || !AnimationsOn()) { animT0_ = 0; return; }
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    animT0_ = t.QuadPart ? t.QuadPart : 1;
    animDx_ = dx; animDy_ = dy;
}

bool Window::PageAnim(float& dx, float& dy, float& opacity) const {
    if (!animT0_) return false;
    LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f);
    const float s = (float)((double)(t.QuadPart - animT0_) / (double)f.QuadPart);
    if (s >= kPageAnimSec) return false;
    const float p = std::clamp(s / kPageAnimSec, 0.f, 1.f);
    const float k = 1 - p;
    const float e = 1 - k * k * k * k;   // a strong ease-out, like Windows' "decelerate" curve
    dx = animDx_ * (1 - e); dy = animDy_ * (1 - e);
    opacity = std::min(1.f, p / 0.45f);
    return true;
}

void Window::StartGlide(Glide& g, float from, float to, float sec) {
    if (shot_ || !hwnd || from == to || !AnimationsOn()) sec = 0;
    g.t0 = motion_; g.from = from; g.to = to; g.sec = sec;
    Invalidate();
}

float Window::At(const Glide& g) const { return Moving(g) ? g.from + (g.to - g.from) * EaseMove(Progress(g)) : g.to; }

bool Window::AnyMoving() const {
    if (Moving(navMove_) || Moving(popupOpen_) || Moving(previewIn_) || Moving(busy_)) return true;
    for (auto& h : hover_) if (Moving(h.second)) return true;
    for (auto& k : knobs_) if (Moving(k.second.slide) || Moving(k.second.press)) return true;
    return false;
}

void Window::TickMotion() {
    if (!AnyMoving() && !(busyOn_ && busySpins_)) { motionQpc_ = 0; return; }
    LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f);
    if (motionQpc_) motion_ += std::min((double)(t.QuadPart - motionQpc_) / (double)f.QuadPart, 1 / 30.);
    motionQpc_ = t.QuadPart;
}

void Window::SyncHover() {
    if (hot_ == hoverWas_) return;
    for (auto it = hover_.begin(); it != hover_.end();)   // (those that have faded out)
        it = !Moving(it->second) && it->second.to == 0 ? hover_.erase(it) : std::next(it);
    if (hoverWas_ != -1) { Glide& g = hover_[hoverWas_]; StartGlide(g, At(g), 0, kHoverSec); }
    if (hot_ != -1) { Glide& g = hover_[hot_]; StartGlide(g, At(g), 1, kHoverSec); }
    hoverWas_ = hot_;
}

float Window::Hover(int i) const {
    if (t_.contrast || shot_) return hot_ == i ? 1.f : 0.f;
    const auto it = hover_.find(i);
    return it == hover_.end() ? 0.f : At(it->second);
}

// "Check for updates" turns into a ring while the check runs. The ring is only on the General page: elsewhere there
// is nothing to draw, and coming back finds it as it should be.
void Window::SyncBusy() {
    if (page_ != kGeneralPage || sub_ >= 0) { busyOn_ = false; busy_ = Glide(); return; }
    const bool want = checking_ || (busyOn_ && busySpins_ && motion_ - busySince_ < kBusyMinSec);
    if (want == busyOn_) return;
    if (want) { busySpins_ = AnimationsOn(); busySince_ = motion_; }
    busyOn_ = want;
    if (busySpins_) StartGlide(busy_, At(busy_), want ? 1.f : 0.f, kControlSec);
    else busy_ = Glide();
}

// Whatever changed a switch (a click, a key, a screen reader, Reset, Undo, an editor), its knob slides over if it is
// on the page shown. A switch seen for the first time, or on another page, is just where it belongs.
void Window::GlideKnobs() {
    for (size_t i = 0; i < ctls.size(); ++i) {
        const Ctl& c = ctls[i];
        if (c.kind != Kind::Toggle || c.page == -2) continue;
        const bool on = ToggleOn((int)i);
        const float to = on ? 1.f : 0.f;
        const auto it = knobs_.find(c.id);
        if (it == knobs_.end()) {
            Knob k;
            k.on = on;
            k.slide.to = to;
            knobs_[c.id] = k;
        } else if (it->second.on != on) {
            it->second.on = on;
            const bool shown = c.page == ActivePage() && Shown(c);
            StartGlide(it->second.slide, shown ? At(it->second.slide) : to, to, kControlSec);
        }
    }
}

// The marker beside the selected page. On its way to another page its leading edge runs ahead of the trailing one,
// so it stretches, as in Windows' own Settings.
bool Window::NavMarker(float& top, float& bottom) const {
    for (auto& c : ctls) {
        if (c.kind != Kind::NavItem || c.owner != page_ || !c.visible) continue;
        const float cy = (c.box.top + c.box.bottom) / 2;
        top = cy - 8; bottom = cy + 8;
        if (Moving(navMove_)) {
            const float p = Progress(navMove_), lead = EaseIn(p);
            const float trail = std::min(lead, EaseMove(p));   // (that curve ends ahead of EaseIn: the marker would shrink)
            const bool down = top > navTop0_;
            top = navTop0_ + (top - navTop0_) * (down ? trail : lead);
            bottom = navBottom0_ + (bottom - navBottom0_) * (down ? lead : trail);
        }
        return true;
    }
    return false;
}

void Window::Write(int i, const std::wstring& v) {
    Ctl& c = ctls[i];
    if (c.action == kProfileName) { Used(L"Profile"); RenameProfileTo(v); return; }
    if (c.key.empty()) return;
    Used(c.key);
    bool overridden = false;
    const std::wstring now = Effective(c, &overridden);
    const bool global = c.appWide || scope_ == 0;
    if (v == now && (global || overridden)) { c.value = v; Invalidate(); return; }
    IniDoc d;
    ReadIni(d);   // fresh: the tray or an editor may have changed it since
    BackupIniOnce(iniPath_);
    d.Set(global ? L"Clock" : scopes_[scope_].section, c.key, v);
    if (!d.Save(iniPath_)) { NotSaved(); return; }
    Saved();
    c.value = v;
    const bool wasOver = c.overridden;
    LoadValues();
    NotifyValue(i);
    if (ctls[i].overridden != wasOver) UiaRaiseStatus(*this, i);
}

void Window::Saved() {
    changed_ = true;
    notSaved_ = false;
    if (host_.ctl) PostMessageW(host_.ctl, host_.reloadMsg, 0, 0);
}

void Window::NotSaved() {
    MessageBeep(MB_ICONWARNING);
    notSaved_ = true;
    iniUnread_ = false;   // LoadValues looks again; if the file is free by now, the note stays with this change
    if (fileNote_ >= 0) ctls[fileNote_].label.clear();   // a screen reader hears it each time
    LoadValues();
}

void Window::ResetOverride(int i) {
    const Ctl& o = ctls[ctls[i].owner];
    IniDoc d;
    ReadIni(d);
    BackupIniOnce(iniPath_);
    bool removed = false;
    if (scope_ > 0) removed = d.Remove(scopes_[scope_].section, o.key);
    else for (auto& sec : o.elsewhereSections) removed |= d.Remove(sec, o.key);   // every monitor back on [Clock]
    if (d.Unread() || (removed && !d.Save(iniPath_))) { NotSaved(); return; }
    if (removed) Saved();
    const int owner = ctls[i].owner;
    LoadValues();
    if (focus_ == i) SetFocusCtl(owner, kbdCues_);
    NotifyValue(owner);
    UiaRaiseStatus(*this, owner);
}

void Window::WriteShowMonitor(int i, bool on) {
    IniDoc d;
    ReadIni(d);
    std::wstring hidden;
    d.Get(L"Clock", L"HiddenMonitors", hidden);
    std::wstring list;
    for (auto& h : SplitSemi(hidden))
        if (_wcsicmp(h.c_str(), ctls[i].monitorId.c_str()) != 0) list += (list.empty() ? L"" : L";") + h;
    if (!on) list += (list.empty() ? L"" : L";") + ctls[i].monitorId;
    BackupIniOnce(iniPath_);
    d.Set(L"Clock", L"HiddenMonitors", list);
    if (!d.Save(iniPath_)) { NotSaved(); return; }
    Saved();
    LoadValues();
    UiaRaiseToggle(*this, i, on);
}

void Window::Undo() {
    IniDoc now;
    ReadIni(now);   // the tray may have brought another profile in just now
    if (!changed_) return;
    EndEdit(false);
    if (sliderPending_) { KillTimer(hwnd, TIMER_SLIDER); sliderPending_ = false; }   // not written back afterwards
    if (original_.empty()) { MessageBeep(MB_ICONWARNING); return; }   // there was no file when the window opened
    std::vector<char> bytes = original_;
    if (IniDoc was; was.LoadBytes(original_) && ProfileInUse(was, iniPath_) != profile_) {
        was.Set(L"Clock", L"Profile", profile_);   // from before it had a name: without one it would be another profile now
        bytes = was.Bytes();
    }
    if (!WriteFileReplace(iniPath_, bytes)) { NotSaved(); return; }
    Saved();
    changed_ = false;
    restoreNote_.clear();
    LoadValues();
    for (size_t i = 0; i < ctls.size(); ++i) if (ctls[i].action == kUndo && focus_ == (int)i) focus_ = -1;
    if (focus_ < 0) MoveFocus(1);
}

void Window::ProfileChanged() {
    nameNote_.clear();
    notSaved_ = false;
    if (host_.ctl) PostMessageW(host_.ctl, host_.reloadMsg, 0, 0);
    LoadValues();
    for (size_t i = 0; i < ctls.size(); ++i) if (ctls[i].action == kProfile) NotifyValue((int)i);
    RequestPreview();
}

void Window::UseProfile(const std::wstring& name) {
    if (name == profile_) return;
    EndEdit(true);
    if (sliderPending_) CommitSlider();   // into the profile it was made in
    BackupIniOnce(iniPath_);
    if (!SwitchProfile(iniPath_, name)) { NotSaved(); return; }
    ProfileChanged();
}

void Window::AddProfile() {
    Used(L"Profile");
    EndEdit(true);
    if (sliderPending_) CommitSlider();
    BackupIniOnce(iniPath_);
    if (!NewProfile(iniPath_, FreeProfileName(iniPath_, profile_, L"Profile", 2))) { NotSaved(); return; }
    ProfileChanged();
    for (size_t i = 0; i < ctls.size(); ++i)   // its name is there to be typed over
        if (ctls[i].action == kProfileName && Shown(ctls[i])) { StartEdit((int)i); break; }
}

void Window::RenameProfileTo(const std::wstring& name) {
    if (name.empty() || name == profile_) { nameNote_.clear(); return; }   // (the callers show the name again)
    int box = -1, list = -1;
    for (size_t i = 0; i < ctls.size(); ++i) {
        if (ctls[i].action == kProfileName) box = (int)i;
        if (ctls[i].action == kProfile) list = (int)i;
    }
    bool taken = false;
    for (auto& o : ctls[list].options)
        taken |= o.value != profile_ && CompareStringOrdinal(o.value.c_str(), -1, name.c_str(), -1, TRUE) == CSTR_EQUAL;
    if (taken || !ValidProfileName(name)) {
        MessageBeep(MB_ICONWARNING);
        nameNote_ = taken ? L"Another profile has that name"
                  : name.size() > kProfileNameMax ? L"A name can have up to " + std::to_wstring(kProfileNameMax) + L" characters"
                  : L"Windows can\u2019t use that as a file name. Leave out \\ / : * ? \" < > | and ;";
        LoadValues();
        UiaRaiseNotice(*this, box, nameNote_, L"OverlookProfileName");
        return;
    }
    if (!RenameProfile(iniPath_, name)) { NotSaved(); return; }
    // The same profile: what Undo changes goes back to has the new name too.
    IniDoc was;
    if (!original_.empty() && was.LoadBytes(original_)) {
        was.Set(L"Clock", L"Profile", name);
        original_ = was.Bytes();
    }
    profile_ = name;
    ProfileChanged();
}

void Window::DeleteProfile() {
    EndEdit(false);
    if (sliderPending_) { KillTimer(hwnd, TIMER_SLIDER); sliderPending_ = false; }
    const std::wstring gone = profile_;
    BackupIniOnce(iniPath_);
    const bool done = DeleteProfileInUse(hwnd, iniPath_);
    ProfileChanged();   // (also when only the switch was made: it is in the list still)
    if (done) before_.erase(gone);
    else if (profile_ == gone) NotSaved();
}

// The question under Restore default settings goes away; the focus returns to the button that asked it.
void Window::CloseRestore() {
    for (size_t i = 0; i < ctls.size(); ++i)
        if (ctls[i].action == kRestore) {
            const bool inside = focus_ >= 0 && ctls[focus_].inExp == ctls[i].exp;
            if (IsExpanded(ctls[i].exp)) SetExpanded(ctls[i].exp, false);
            if (inside) SetFocusCtl((int)i, kbdCues_);
        }
}

// Overlook.ini as a first install writes it, after keeping the one there is as a copy. Undo changes still goes back
// to the file as it was when the window opened.
void Window::RestoreDefaults() {
    EndEdit(false);
    if (sliderPending_) { KillTimer(hwnd, TIMER_SLIDER); sliderPending_ = false; }
    IniDoc now;
    ReadIni(now);   // (the first bytes, for Undo, if the file couldn't be read until now)
    std::wstring kept;
    if (now.Unread() || !RestoreDefaultIni(iniPath_, kept)) { CloseRestore(); NotSaved(); return; }
    restoreNote_ = kept.empty() ? L"The settings were the defaults already"
                                : L"Done. Your settings from before are the profile \u201C" + kept + L"\u201D, and Undo changes brings them back while this window is open";
    if (!kept.empty()) Saved();
    CloseRestore();
    LoadValues();
    for (size_t i = 0; i < ctls.size(); ++i) if (ctls[i].action == kRestore) UiaRaiseNotice(*this, (int)i, restoreNote_, L"OverlookRestore");
}

void Window::SetScope(int s) {
    if (s < 0 || s >= (int)scopes_.size() || s == scope_) return;
    EndEdit(true);
    if (sliderPending_) CommitSlider();   // into the scope it was made in
    scope_ = s;
    ctls[0].value = std::to_wstring(s);
    knobs_.clear();   // another monitor's switches, not the same ones changing: they don't slide
    LoadValues();
    NotifyValue(0);
    UiaRaiseStructure(*this, UiaNode::Pane);   // every row's "Set for ... only", Reset and strip may differ
    RequestPreview();   // another monitor's clock
}

// ================================================================== values for display and UIA

std::wstring Window::Display(const Ctl& c, const std::wstring& v) const {
    switch (c.kind) {
    case Kind::Toggle: return ParseBool(v, ParseBool(c.defValue, false)) ? L"On" : L"Off";
    case Kind::Slider: {   // as the clock reads it: a value past the track's end is shown as it is
        const double x = std::clamp(ParseNum(v, ParseNum(c.defValue, c.lo)), c.clampLo, c.clampHi);
        return x == 0 && !c.zeroText.empty() ? c.zeroText : Fmt(x, c.decimals) + c.unit;
    }
    case Kind::Combo:
        for (auto& o : c.options) if (_wcsicmp(o.value.c_str(), v.c_str()) == 0) return o.label;
        return v;
    case Kind::Color: case Kind::Edit: return c.key == L"Color" && !NormalColor(v).empty() ? NormalColor(v) : v;
    default: return v;
    }
}

// All monitors: the shown monitors whose own [Monitor ...] section sets this key, so a change
// here doesn't reach them.
void Window::FindOverrides(Ctl& c) const {
    c.elsewhere.clear();
    c.elsewhereSections.clear();
    if (scope_ != 0 || c.appWide || c.key.empty() || !c.monitorId.empty() || c.kind == Kind::Edit && c.key == L"Color") return;
    std::wstring names;
    int count = 0;
    std::wstring single;
    for (auto& m : monitors_) {
        std::wstring v;
        bool has = false;
        for (auto& sec : doc_.Sections()) {
            if (sec.size() <= 8 || _wcsnicmp(sec.c_str(), L"Monitor ", 8) != 0) continue;
            const int f = FindMonitor(allMons_, sec.substr(8));
            if (f < 0 || allMons_[f].handle != m.mon.handle) continue;
            std::wstring x;
            if (doc_.Get(sec, c.key, x) && !(Trim(x).empty() && (c.kind == Kind::Toggle || c.kind == Kind::Slider))) {
                v = x;
                has = true;
                if (std::find(c.elsewhereSections.begin(), c.elsewhereSections.end(), sec) == c.elsewhereSections.end())
                    c.elsewhereSections.push_back(sec);
            }
        }
        if (!has) continue;
        const std::wstring name = m.mon.name.empty() ? m.mon.device : m.mon.name;
        names += (names.empty() ? L"" : L", ") + name;
        single = Display(c, v);
        ++count;
    }
    if (count == 1) c.elsewhere = names + L" keeps its own: " + single;
    else if (count > 1) c.elsewhere = names + L" keep their own values";
}

// An app-wide setting on a page that is otherwise per monitor, while a monitor is chosen: changing it changes them all.
bool Window::SharedHere(const Ctl& c) const {
    return c.appWide && scope_ > 0 && c.monitorId.empty() && (c.page < kGeneralPage || c.page >= kSubBase);
}

// The accent dot before a card's title: the monitor chosen has its own value, for it or for a setting inside.
bool Window::HasDot(int lc) const {
    return scope_ > 0 && ((ctls[lc].overridden && !ctls[lc].appWide) || !OwnInside(lc).empty());
}

std::wstring Window::ShownDesc(int i) const {
    const Ctl& c = ctls[i];
    std::wstring d = c.desc;
    if (SharedHere(c) && !c.tagged) d = d.empty() ? L"The same on every monitor" : L"The same on every monitor. " + d;
    if (const std::wstring own = OwnInside(i); !own.empty())
        d += (d.empty() ? L"" : L". ") + (scope_ > 0 ? L"Only on " + scopeName_ + L": " + own : L"Not the same on every monitor: " + own);
    return d;
}

// The line in a card's bottom strip, beside its Reset / "Use for all" button; "" when there is no button.
std::wstring Window::StripText(const Item& it) const {
    int setting = -1, reset = -1;
    for (int i : it.ctls) {
        if (ctls[i].kind == Kind::Reset) reset = i;
        else if (setting < 0) setting = i;
    }
    if (reset < 0 || setting < 0 || !ctls[reset].visible) return L"";
    const Ctl& c = ctls[setting];
    if (scope_ > 0) return L"Only on " + scopeName_ + L". All monitors: " + (c.allText.empty() ? L"empty" : c.allText);
    return c.elsewhere;
}

bool Window::ToggleOn(int i) const {
    const Ctl& c = ctls[i];
    return ParseBool(c.value, ParseBool(c.defValue, false));
}

double Window::SliderValue(int i) const {
    const Ctl& c = ctls[i];
    return std::clamp(ParseNum(c.value, ParseNum(c.defValue, c.lo)), c.clampLo, c.clampHi);
}

double Window::SliderMin(int i) const { return std::min(ctls[i].lo, SliderValue(i)); }
double Window::SliderMax(int i) const { return std::max(ctls[i].hi, SliderValue(i)); }

std::wstring Window::ValueText(int i) const {
    const Ctl& c = ctls[i];
    switch (c.kind) {
    case Kind::Toggle: return ToggleOn(i) ? L"On" : L"Off";
    case Kind::Slider: {
        const double v = SliderValue(i);
        if (v == 0 && !c.zeroText.empty()) return c.zeroText;
        return Fmt(v, c.decimals) + c.unit;
    }
    case Kind::Combo:
        if (c.action == kScope && !c.enabled) return c.options.empty() ? c.value : c.options[0].label;   // General, About
        for (auto& o : c.options) if (_wcsicmp(o.value.c_str(), c.value.c_str()) == 0) return o.label;
        return c.value;
    case Kind::NavItem: return L"";
    default: return c.value;
    }
}

std::wstring Window::UiaName(int i) const {
    const Ctl& c = ctls[i];
    if (c.kind == Kind::Reset)
        return scope_ > 0 ? L"Reset " + ctls[c.owner].label + L" to the value for all monitors"
                          : L"Use the value for all monitors for " + ctls[c.owner].label;
    if (c.kind == Kind::Color) return c.label + L", " + c.value;
    if (c.look == LinkLook::Line) return c.label + L", in Windows";
    if (c.kind == Kind::Chevron)   // (the expander's title, or the sub-page's)
        return c.subPage >= 0 ? L"Open " + c.label + L" settings" : (IsExpanded(c.exp) ? L"Collapse " : L"Expand ") + c.label;
    if (c.kind == Kind::Link || c.kind == Kind::Button) {   // a button in a row whose label isn't shown on its own
        const int rl = RowLabelFor(i);
        if (rl >= 0 && c.action == kCopyDigest) return c.label == L"Copied" ? c.label : c.label + L" " + ctls[rl].label;
        if (rl >= 0 && (c.action == kOpenFolder || c.action == kPlayOne || c.action == kPlayAll)) return c.label + L": " + ctls[rl].label;
    }
    return c.label;
}

// Rows like "Settings and logs" + Open folder keep their title in a hidden control (page -3) in front of the
// visible ones: the label a screen reader needs to tell two "Copy"/"Open" actions apart.
int Window::RowLabelFor(int i) const {
    for (auto* v : { &pages_, &subs_ })
        for (auto& p : *v)
            for (auto& it : p.items) {
                if (std::find(it.ctls.begin(), it.ctls.end(), i) == it.ctls.end()) continue;
                const int l = it.ctls[0];
                return l != i && ctls[l].page == -3 ? l : -1;
            }
    return -1;
}

std::wstring Window::UiaItemStatus(int i) const {
    const Ctl& c = ctls[i];
    std::wstring s;
    if (IsNew(i)) s = L"New";
    else if (c.kind == Kind::NavItem || c.kind == Kind::Chevron)   // (a card's chevron: what leads there)
        for (int k : NewInside(i)) s += (s.empty() ? L"New inside: " : L", ") + ctls[k].label;
    const std::wstring own = c.overridden && scope_ > 0 && !c.appWide && c.monitorId.empty() && c.kind != Kind::Reset
                                 ? L"Set for " + scopeName_ + L" only" : c.elsewhere;
    return s.empty() || own.empty() ? s + own : s + L". " + own;
}

std::wstring Window::UiaHelp(int i) const {
    const Ctl& c = ctls[i];
    if (c.action == kCopyDigest) return L"";   // (its hash is the full description, so it isn't read out at once)
    std::wstring d = ShownDesc(i);
    if (SharedHere(c) && c.tagged) d = d.empty() ? L"The same on every monitor" : L"The same on every monitor. " + d;
    if (d.empty() && (c.kind == Kind::Link || c.kind == Kind::Button)) {   // the row's line: the update status...
        const int rl = RowLabelFor(i);
        if (rl >= 0 && c.action != kOpenFolder && c.action != kWhatsNew && c.action != kGetUpdate) d = ctls[rl].desc;
    }
    auto add = [&](const std::wstring& s) { if (!s.empty()) d += (d.empty() ? L"" : L". ") + s; };
    add(UiaItemStatus(i));
    if (!c.enabled && !c.dependsOn.empty()) {   // why it is greyed
        const bool invert = c.dependsOn[0] == L'!';
        const size_t eq = c.dependsOn.find(L'=');   // "Key=value" (UpdateEnabled)
        const std::wstring key = invert ? c.dependsOn.substr(1) : c.dependsOn.substr(0, eq);
        for (auto& t : ctls) {
            if (t.key != key || t.kind != (eq == std::wstring::npos ? Kind::Toggle : Kind::Combo)) continue;
            if (t.kind == Kind::Toggle) add(L"Needs " + t.label + (invert ? L" off" : L" on"));
            for (auto& o : t.options) if (o.value == c.dependsOn.substr(eq + 1)) add(L"Needs " + t.label + L" set to " + o.label);
            break;
        }
    }
    return d;
}

int Window::PopupItemAt(POINT pt) const {
    if (popup_.ctl < 0 || !hwnd) return -1;
    ScreenToClient(hwnd, &pt);
    const float x = pt.x / scale_, y = pt.y / scale_;
    if (!Inside(popup_.rc, x, y)) return -1;
    const int k = (int)((y - popup_.rc.top - 4) / popup_.itemH), o = popup_.first + k;
    return k >= 0 && k < popup_.shown && o < (int)ctls[popup_.ctl].options.size() ? o : -1;
}

bool Window::UiaSelectOption(int opt) {
    if (popup_.ctl < 0 || opt < 0 || opt >= (int)ctls[popup_.ctl].options.size()) return false;
    popup_.hot = opt;
    ClosePopup(true);   // (the same guard: the chosen item is not written again)
    return true;
}

void Window::UiaPopupShow(int opt) {
    if (popup_.ctl < 0 || opt < 0 || opt >= (int)ctls[popup_.ctl].options.size() || popup_.shown <= 0) return;
    const int n = (int)ctls[popup_.ctl].options.size();
    popup_.first = std::clamp(std::clamp(popup_.first, opt - popup_.shown + 1, opt), 0, std::max(0, n - popup_.shown));
    Invalidate();
}

// The tree a screen reader sees: the scope list, the page list (a tab control), the page (a breadcrumb in a
// sub-page, its title, then its sections, notes, rows and cards; an open expander's card holds its rows),
// then the footer. Collapsed rows are not in it.
std::vector<UiaNode> Window::UiaTree() const {
    std::vector<UiaNode> t(1);
    auto put = [&](int parent, UiaNode n) {
        n.parent = parent;
        t.push_back(std::move(n));
        const int k = (int)t.size() - 1;
        t[parent].kids.push_back(k);
        return k;
    };
    const D2D1_RECT_F cr = ContentRect();
    const float dy = cr.top - scroll_;
    auto place = [&](UiaNode& n, D2D1_RECT_F r, bool scrolls) {
        if (scrolls) { r.top += dy; r.bottom += dy; }
        n.offscreen = scrolls && (r.bottom <= cr.top || r.top >= cr.bottom);
        n.rc = n.offscreen ? RECT{} : ToScreen(r);
    };
    auto ctlNode = [&](int parent, int i) {
        UiaNode n;
        n.type = UiaNode::Ctl; n.ctl = i; n.a = ctls[i].id;
        const int k = put(parent, n);
        if (popup_.ctl == i && !ctls[i].options.empty()) {   // an open drop-down: its list, and the items
            UiaNode l;
            l.type = UiaNode::PopupList; l.a = ctls[i].id; l.name = ctls[i].label;
            place(l, popup_.rc, false);
            const int lk = put(k, l);
            const int cnt = (int)ctls[i].options.size();
            for (int o = 0; o < cnt; ++o) {
                const Option& op = ctls[i].options[o];
                UiaNode m;
                m.type = UiaNode::PopupItem; m.a = ctls[i].id; m.b = o;
                m.name = op.label.empty() ? op.value : op.label;
                if (ctls[i].kind == Kind::EditCombo) m.help = op.value;
                m.pos = o + 1; m.size = cnt;
                m.selected = o == popup_.sel; m.focused = o == popup_.hot;
                m.offscreen = o < popup_.first || o >= popup_.first + popup_.shown;
                if (!m.offscreen) {
                    const float top = popup_.rc.top + 4 + (o - popup_.first) * popup_.itemH;
                    m.rc = ToScreen({ popup_.rc.left + 4, top, popup_.rc.right - 4, top + popup_.itemH });
                }
                put(lk, m);
            }
        }
        return k;
    };
    auto rowCtls = [&](int parent, const Item& it) {   // the setting's controls, then its Reset (after the setting)
        for (int i : it.ctls) if (Shown(ctls[i]) && ctls[i].kind != Kind::Reset) ctlNode(parent, i);
        for (int i : it.ctls) if (Shown(ctls[i]) && ctls[i].kind == Kind::Reset) ctlNode(parent, i);
    };

    if (Shown(ctls[0])) ctlNode(0, 0);   // "Settings for"
    {
        UiaNode n;
        n.type = UiaNode::Tab; n.name = L"Pages";
        n.rc = ToScreen({ 0, kNavTop, kPaneW, h_ });
        const int tab = put(0, n);
        std::vector<int> navs;
        for (size_t i = 0; i < ctls.size(); ++i)
            if (ctls[i].kind == Kind::NavItem && Shown(ctls[i])) navs.push_back((int)i);
        for (size_t k = 0; k < navs.size(); ++k) {
            const int c = ctlNode(tab, navs[k]);
            t[c].pos = (int)k + 1; t[c].size = (int)navs.size();
            t[c].selected = ctls[navs[k]].owner == page_;
        }
    }
    {
        UiaNode pn;
        pn.type = UiaNode::Pane; pn.name = Cur().name;
        pn.rc = ToScreen({ kPaneW, 0, w_, h_ });
        const int pane = put(0, pn);
        UiaNode ti;
        ti.type = UiaNode::Title; ti.name = Cur().name; ti.heading = 1;
        ti.rc = ToScreen({ ColLeft() + 2, 14, ColRight(), kTitleH - 14 });
        if (sub_ >= 0) {   // "Weather > Effects": a group with the parent's link, then this page's name
            UiaNode b;
            b.type = UiaNode::Breadcrumb; b.name = L"Breadcrumb";
            b.rc = ti.rc;
            const int bk = put(pane, b);
            if (crumb_ >= 0 && Shown(ctls[crumb_])) ctlNode(bk, crumb_);
            put(bk, ti);
        } else {
            put(pane, ti);
        }
        if (allSeen_ >= 0 && Shown(ctls[allSeen_])) ctlNode(pane, allSeen_);
        const Page& pg = Cur();
        const bool isSub = sub_ >= 0;
        const int pi = isSub ? sub_ : page_;
        int group = -1, groupExp = 0;
        for (size_t x = 0; x < pg.items.size(); ++x) {
            const Item& it = pg.items[x];
            const int ik = UiaItemKey(isSub, pi, x);
            if (it.inExp != groupExp) group = -1, groupExp = 0;
            const int parent = it.inExp && group >= 0 ? group : pane;
            if (Empty(it.rc) && it.ctls.empty()) continue;   // a note with nothing to say, or inside a closed expander
            if (!it.header.empty()) {
                UiaNode n;
                n.type = UiaNode::Header; n.a = ik; n.name = it.header; n.heading = 2;
                place(n, it.rc, true);
                put(pane, n);
                continue;
            }
            if (it.ctls.empty()) {
                UiaNode n;
                n.a = ik;
                place(n, it.rc, true);
                if (it.noteKind == kPreview) {
                    n.type = UiaNode::Preview;
                    n.name = PreviewKind() == 2 ? L"Screensaver preview on " + PreviewName() : L"Live preview of the clock on " + PreviewName();
                    if (!prev_.effect.empty()) n.help = L"The " + prev_.effect + L" effect is on but is not drawn in the preview";
                } else if (it.noteKind == kAbout) {
                    n.type = UiaNode::Text;
                    n.name = std::wstring(L"Overlook. Version " OVERLOOK_VERSION_W L". ") + kTagline;
                } else {
                    n.type = UiaNode::Text; n.name = it.note; n.live = it.noteKind != kStatic;
                }
                put(parent, n);
                continue;
            }
            bool shown = false;
            for (int i : it.ctls) shown |= Shown(ctls[i]);
            if (!shown) continue;
            if (it.expId) {   // an expander's card: its header controls, and the rows inside while it is open
                int owner = -1;
                for (int i : it.ctls) if (ctls[i].kind != Kind::Reset && ctls[i].kind != Kind::Chevron) { owner = i; break; }
                if (owner < 0) for (int i : it.ctls) if (ctls[i].kind == Kind::Chevron) owner = i;
                UiaNode n;
                n.type = UiaNode::Expander; n.a = it.expId; n.expanded = it.expanded;
                n.name = ctls[owner].label;
                n.help = ShownDesc(owner);
                place(n, !Empty(it.grp) ? it.grp : it.rc, true);
                group = put(pane, n);
                groupExp = it.expId;
                rowCtls(group, it);
                continue;
            }
            rowCtls(parent, it);
        }
    }
    for (size_t i = 0; i < ctls.size(); ++i) {   // the footer: Undo, the ini link, the debug label
        const Ctl& c = ctls[i];
        if (c.page == -1 && Shown(c) && c.look != LinkLook::Crumb && c.look != LinkLook::Title && (c.kind == Kind::Button || c.kind == Kind::Link || c.kind == Kind::Static))
            ctlNode(0, (int)i);
    }
    return t;
}

std::vector<long long> Window::UiaSig() const {
    std::vector<long long> s;
    for (auto& n : UiaTree()) { s.push_back(n.type); s.push_back(n.a); s.push_back(n.b); s.push_back(n.parent); }
    return s;
}

int Window::CtlIndex(int id) const {
    for (size_t i = 0; i < ctls.size(); ++i) if (ctls[i].id == id && ctls[i].page != -2) return (int)i;
    return -1;
}

std::vector<int> Window::UiaOrder() const {
    std::vector<int> out;
    auto paneEnd = [&](const Ctl& c) {   // (the title's links come with the page, not at the end)
        return (c.kind == Kind::Button || c.kind == Kind::Link || c.kind == Kind::Static) && c.look != LinkLook::Crumb && c.look != LinkLook::Title;
    };
    for (size_t i = 0; i < ctls.size(); ++i)
        if (ctls[i].page == -1 && ctls[i].visible && !paneEnd(ctls[i])) out.push_back((int)i);
    for (auto& it : Cur().items)
        for (int i : it.ctls) if (Shown(ctls[i])) out.push_back(i);
    for (size_t i = 0; i < ctls.size(); ++i)
        if (ctls[i].page == -1 && ctls[i].visible && paneEnd(ctls[i])) out.push_back((int)i);   // the footer last
    return out;
}

std::vector<int> Window::FocusOrder() const {
    std::vector<int> out;
    for (int i : UiaOrder()) {
        const Ctl& c = ctls[i];
        if (!c.enabled || !c.visible || c.kind == Kind::Static) continue;
        if (c.kind == Kind::NavItem && c.owner != page_) continue;   // the page list is one tab stop
        out.push_back(i);
    }
    return out;
}

RECT Window::ToScreen(const D2D1_RECT_F& r) const {
    RECT rc{ (LONG)std::floor(r.left * scale_), (LONG)std::floor(r.top * scale_),
             (LONG)std::ceil(r.right * scale_), (LONG)std::ceil(r.bottom * scale_) };
    if (hwnd) MapWindowPoints(hwnd, nullptr, (POINT*)&rc, 2);   // (--settings-shot has no window: client px)
    return rc;
}

RECT Window::ScreenRect(int i) const { return ToScreen(ViewRect(i)); }

bool Window::Offscreen(int i) const {
    if (ctls[i].page < 0) return false;
    const D2D1_RECT_F r = ViewRect(i), c = ContentRect();
    return r.bottom <= c.top || r.top >= c.bottom;
}

int Window::CtlAtScreen(POINT pt) const {
    ScreenToClient(hwnd, &pt);
    return HitTest(pt.x / scale_, pt.y / scale_);
}

void Window::UiaFocus(int i, bool select) {
    if (i < 0 || !Shown(ctls[i])) return;
    if (ctls[i].kind == Kind::NavItem && (ctls[i].owner != page_ || (select && sub_ >= 0))) SetPage(ctls[i].owner);
    SetFocusCtl(i, true);
}
void Window::UiaToggle(int i) { if (ctls[i].enabled) Activate(i); }
void Window::UiaInvoke(int i) { if (ctls[i].enabled) Activate(i); }
void Window::UiaSetRange(int i, double v) { if (ctls[i].enabled && ctls[i].kind == Kind::Slider) SetSlider(i, v, true); }
void Window::UiaExpand(int i, bool open) {
    if (!ctls[i].enabled) return;
    if (ctls[i].kind == Kind::Chevron) {
        if (ctls[i].subPage >= 0) { if (open) OpenSub(ctls[i].subPage, i); else CloseSub(true); }
        else SetExpanded(ctls[i].exp, open);
        return;
    }
    if (open && popup_.ctl != i) OpenPopup(i);
    if (!open && popup_.ctl == i) ClosePopup(false);
}

bool Window::UiaSetValue(int i, const std::wstring& v) {
    if (ctls[i].action == kProfile && ReadProfiles()) LoadValues();   // (as OpenPopup)
    Ctl& c = ctls[i];
    if (!c.enabled) return false;
    switch (c.kind) {
    case Kind::Combo:
        for (size_t o = 0; o < c.options.size(); ++o)
            if (_wcsicmp(c.options[o].label.c_str(), v.c_str()) == 0 || _wcsicmp(c.options[o].value.c_str(), v.c_str()) == 0) {
                // The value it already has changes nothing (in a monitor's scope a write would pin it as an override).
                if (_wcsicmp(c.options[o].value.c_str(), c.value.c_str()) != 0) SelectOption(i, (int)o);
                return true;
            }
        return false;
    case Kind::Edit: case Kind::EditCombo: case Kind::Color: {
        if (editing_ == i) EndEdit(false);
        std::wstring s = Trim(v);
        if (c.key == L"Color") { s = NormalColor(s); if (s.empty()) return false; }
        if (c.key == L"DebugTime") { s = NormalTime(s); if (s.empty()) return false; }
        if (s == c.value) return true;
        Write(i, s);
        return true;
    }
    case Kind::Slider: {
        wchar_t* end = nullptr;
        const double d = wcstod(v.c_str(), &end);
        if (end == v.c_str()) return false;
        SetSlider(i, d, true);
        return true;
    }
    default: return false;
    }
}

// ================================================================== theme, fonts, target

// DWMWA_SYSTEMBACKDROP_TYPE (38): 2 = Mica (DWMSBT_MAINWINDOW), 1 = none. Windows 11 22621 and later
// take it; before that the call fails and the window stays opaque. The frame is extended over the whole
// client only while the backdrop shows: its transparent pixels would be black without one.
static bool SetBackdrop(HWND hwnd, bool on) {
    int type = on ? 2 : 1;
    const bool ok = SUCCEEDED(DwmSetWindowAttribute(hwnd, 38, &type, sizeof(type)));
    MARGINS m = ok && on ? MARGINS{ -1, -1, -1, -1 } : MARGINS{};
    DwmExtendFrameIntoClientArea(hwnd, &m);
    return ok && on;
}

static void ApplyTitleBar(HWND hwnd, const Theme& t) {
    const BOOL dark = t.dark;
    DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    // With Mica (and in high contrast) the system draws the caption; otherwise it takes the page colour.
    const COLORREF cap = t.contrast || t.mica ? 0xFFFFFFFF /*DWMWA_COLOR_DEFAULT*/ : ToRef(t.bg);
    DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &cap, sizeof(cap));
}

// The palette, and whether the window shows Mica. Re-run on every theme change (WM_SETTINGCHANGE,
// WM_SYSCOLORCHANGE, WM_THEMECHANGED). With Mica the page and nav are transparent and cards, controls
// and dividers are the translucent Windows 11 layers; without it (Windows 10 / early 11, high contrast,
// transparency off is handled by DWM itself) the same layers flattened over #202020 / #F3F3F3.
void Window::LoadTheme() {
    HIGHCONTRASTW hc{ sizeof(hc) };
    SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0);
    const bool highContrast = forceTheme_ < 0 && (hc.dwFlags & HCF_HIGHCONTRASTON);
    Theme& t = t_;
    const bool micaWas = mica_;
    // Only when it changes: setting the backdrop again on each of the several theme messages Windows sends
    // makes DWM restart Mica's fade, so the window washed out for a moment on a light/dark switch.
    if (hwnd && backdropWanted_ != (highContrast ? 0 : 1)) {
        backdropWanted_ = highContrast ? 0 : 1;
        mica_ = SetBackdrop(hwnd, !highContrast);
    }
    if (highContrast) {
        mica_ = false;
        const auto sys = [](int i) { return FromRef(GetSysColor(i)); };
        t.contrast = true;
        t.mica = false;
        t.bg = t.pane = t.card = t.cardHover = t.cardPress = t.ctlFill = t.ctlHover = t.popup = t.subRow = sys(COLOR_WINDOW);
        t.text = t.text2 = t.cardStroke = t.divider = t.ctlStroke = t.ctlStrokeBottom = t.toggleOff = t.focus = t.track = sys(COLOR_WINDOWTEXT);
        t.disabled = sys(COLOR_GRAYTEXT);
        t.accent = t.accentHover = t.selFill = sys(COLOR_HIGHLIGHT);
        t.onAccent = sys(COLOR_HIGHLIGHTTEXT);
        t.link = sys(COLOR_HOTLIGHT);
        t.dark = GetRValue(GetSysColor(COLOR_WINDOW)) < 128;
    } else {
        t.contrast = false;
        t.dark = forceTheme_ >= 0 ? forceTheme_ == 0 : !AppsLight();
        t.mica = mica_;
        const D2D1_COLOR_F clear = Rgb(0, 0, 0, 0);
        if (t.dark) {
            t.text = Rgb(255, 255, 255); t.text2 = Rgb(200, 200, 200); t.disabled = Rgb(118, 118, 118);
            t.toggleOff = Rgb(200, 200, 200); t.focus = Rgb(255, 255, 255);
            t.popup = Rgb(44, 44, 44); t.track = Rgb(140, 140, 140);
            if (mica_) {
                t.bg = t.pane = clear;
                t.card = Rgb(255, 255, 255, .05f); t.cardHover = Rgb(255, 255, 255, .08f); t.cardPress = Rgb(255, 255, 255, .035f);
                t.cardStroke = Rgb(0, 0, 0, .28f); t.divider = Rgb(255, 255, 255, .07f); t.subRow = Rgb(255, 255, 255, .02f);
                t.ctlFill = Rgb(255, 255, 255, .06f); t.ctlHover = Rgb(255, 255, 255, .09f); t.ctlStroke = Rgb(255, 255, 255, .08f);
                t.ctlStrokeBottom = Rgb(255, 255, 255, .22f); t.selFill = Rgb(255, 255, 255, .07f);
            } else {
                t.bg = t.pane = Rgb(32, 32, 32);
                t.card = Rgb(43, 43, 43); t.cardHover = Rgb(50, 50, 50); t.cardPress = Rgb(38, 38, 38); t.cardStroke = Rgb(28, 28, 28);
                t.divider = Rgb(55, 55, 55); t.subRow = Rgb(46, 46, 46);
                t.ctlFill = Rgb(55, 55, 55); t.ctlHover = Rgb(61, 61, 61); t.ctlStroke = Rgb(66, 66, 66);
                t.ctlStrokeBottom = Rgb(154, 154, 154); t.selFill = Rgb(58, 58, 58);
            }
        } else {
            t.text = Rgb(27, 27, 27); t.text2 = Rgb(96, 96, 96); t.disabled = Rgb(160, 160, 160);
            t.toggleOff = Rgb(96, 96, 96); t.focus = Rgb(27, 27, 27);
            t.popup = Rgb(249, 249, 249); t.track = Rgb(139, 139, 139);
            if (mica_) {
                t.bg = t.pane = clear;
                t.card = Rgb(255, 255, 255, .70f); t.cardHover = Rgb(255, 255, 255, .85f); t.cardPress = Rgb(255, 255, 255, .55f);
                t.cardStroke = Rgb(0, 0, 0, .06f); t.divider = Rgb(0, 0, 0, .06f); t.subRow = Rgb(255, 255, 255, .35f);
                t.ctlFill = Rgb(255, 255, 255, .75f); t.ctlHover = Rgb(255, 255, 255, .90f); t.ctlStroke = Rgb(0, 0, 0, .07f);
                t.ctlStrokeBottom = Rgb(0, 0, 0, .35f); t.selFill = Rgb(0, 0, 0, .05f);
            } else {
                t.bg = t.pane = Rgb(243, 243, 243);
                t.card = Rgb(251, 251, 251); t.cardHover = Rgb(246, 246, 246); t.cardPress = Rgb(247, 247, 247); t.cardStroke = Rgb(229, 229, 229);
                t.divider = Rgb(236, 236, 236); t.subRow = Rgb(252, 252, 252);
                t.ctlFill = Rgb(254, 254, 254); t.ctlHover = Rgb(249, 249, 249); t.ctlStroke = Rgb(229, 229, 229);
                t.ctlStrokeBottom = Rgb(134, 134, 134); t.selFill = Rgb(237, 237, 237);
            }
        }
        // A vivid green, like macOS. Dark: Apple's system green for the accent and for links (7.0:1 on the
        // card). Light: that green is only 2.2:1 on the (70 % white over Mica #F3F3F3 = #FBFBFB) card, so
        // there the accent, which is the switch's on fill, the slider and the override dot, is #248A3D
        // (4.3:1 on the card, 4.0:1 on the page; the 3:1 minimum for graphics), and link text and the
        // accent-filled button are #1E7B34: 5.2:1 for text on the card, 4.8:1 on the page, and 5.3:1 for
        // white text on the button. (The opaque fallback's card is #FBFBFB too, the same ratios.)
        t.accent = t.dark ? Rgb(48, 209, 88) : Rgb(36, 138, 61);
        t.link = t.dark ? Rgb(48, 209, 88) : Rgb(30, 123, 52);
        t.onAccent = Rgb(255, 255, 255);
        t.accentHover = t.accent;
        t.accentHover.a = 0.9f;
    }
    if (hwnd) {
        ApplyTitleBar(hwnd, t_);
        if (mica_ != micaWas) ResetTarget();   // the target's alpha mode follows
    }
}

// Light/dark, high contrast or system colours changed. Mica switches its tint at once, so the window is
// repainted now rather than at the next WM_PAINT: otherwise the old palette shows over the new backdrop
// (white cards on dark Mica, white text on light Mica) for a few frames.
void Window::ThemeChanged() {
    LoadTheme();
    if (editBrush_) { DeleteObject(editBrush_); editBrush_ = nullptr; }
    if (!hwnd) return;
    RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
    SetTimer(hwnd, TIMER_THEME, 400, nullptr);
}

void Window::CreateFonts() {
    if (!dw_) return;
    ComPtr<IDWriteFontCollection> sys;
    dw_->GetSystemFontCollection(&sys);
    auto has = [&](const wchar_t* name) { UINT32 i; BOOL e = FALSE; return sys && SUCCEEDED(sys->FindFamilyName(name, &i, &e)) && e; };
    family_ = has(L"Segoe UI Variable Text") ? L"Segoe UI Variable Text" : L"Segoe UI";
    const std::wstring display = has(L"Segoe UI Variable Display") ? L"Segoe UI Variable Display" : family_;
    iconFamily_ = has(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
    auto make = [&](const std::wstring& fam, float size, DWRITE_FONT_WEIGHT w, bool wrap, ComPtr<IDWriteTextFormat>& out) {
        out.Reset();
        dw_->CreateTextFormat(fam.c_str(), nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &out);
        if (!out) return;
        out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap) {
            ComPtr<IDWriteInlineObject> sign;
            dw_->CreateEllipsisTrimmingSign(out.Get(), &sign);
            DWRITE_TRIMMING tr{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            out->SetTrimming(&tr, sign.Get());
        }
    };
    make(family_, 14, DWRITE_FONT_WEIGHT_NORMAL, false, body_);
    make(family_, 14, DWRITE_FONT_WEIGHT_NORMAL, true, bodyWrap_);
    make(family_, 14, DWRITE_FONT_WEIGHT_NORMAL, false, bodyRight_);
    make(family_, 12, DWRITE_FONT_WEIGHT_NORMAL, true, caption_);
    make(family_, 14, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, strong_);
    make(display, 28, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, title_);
    make(iconFamily_, 16, DWRITE_FONT_WEIGHT_NORMAL, false, icon_);
    make(iconFamily_, 12, DWRITE_FONT_WEIGHT_NORMAL, false, iconSmall_);
    make(iconFamily_, 20, DWRITE_FONT_WEIGHT_NORMAL, false, iconRow_);
    make(display, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, iconText_);   // text icons: about a glyph's size
    make(display, 20, DWRITE_FONT_WEIGHT_SEMI_BOLD, false, name_);
    make(family_, 11, DWRITE_FONT_WEIGHT_BOLD, false, badge_);

    // The EDIT control's font, at the window's DPI.
    if (editFont_) DeleteObject(editFont_);
    editFont_ = CreateFontW(-(int)std::lround(14 * scale_), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, family_.c_str());
    if (edit_) SendMessageW(edit_, WM_SETFONT, (WPARAM)editFont_, TRUE);
}

bool Window::CreateTarget() {
    if (rt_) return true;
    RECT rc; GetClientRect(hwnd, &rc);
    // With Mica: premultiplied alpha (cleared transparent each frame), so the backdrop shows through.
    const D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, mica_ ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE), dpi_, dpi_);
    const D2D1_HWND_RENDER_TARGET_PROPERTIES hp = D2D1::HwndRenderTargetProperties(hwnd,
        D2D1::SizeU((UINT32)std::max<LONG>(1, rc.right), (UINT32)std::max<LONG>(1, rc.bottom)));
    ComPtr<ID2D1HwndRenderTarget> h;
    if (FAILED(d2d_->CreateHwndRenderTarget(rp, hp, &h))) return false;
    hwndRt_ = h;
    rt_ = h;
    rt_->CreateSolidColorBrush(t_.text, &brush_);
    return true;
}

// ================================================================== layout

float Window::Snap(float v) const { return std::round(v * scale_) / scale_; }

D2D1_RECT_F Window::ContentRect() const { return { kPaneW, kTitleH, w_, h_ - (debug_ ? kFooterH : 0) - fileNoteH_ }; }
// The page column (title and cards) is at most kMaxCardW wide. In a wider window (maximised, say) it is centred in
// the space right of the nav pane, as in Windows Settings, instead of staying at the left with a gap on the right.
float Window::ColLeft() const { return kPaneW + 4 + std::max(0.f, (w_ - 24 - (kPaneW + 4) - kMaxCardW) / 2); }
float Window::ColRight() const { return std::min(w_ - 24, ColLeft() + kMaxCardW); }

D2D1_RECT_F Window::ViewRect(int i) const {
    D2D1_RECT_F r = ctls[i].box;
    if (ctls[i].page >= 0) {
        const float dy = ContentRect().top - scroll_;
        r.top += dy; r.bottom += dy;
    }
    return r;
}

float Window::TextWidth(const std::wstring& s, IDWriteTextFormat* f) const {
    ComPtr<IDWriteTextLayout> l;
    if (!f || FAILED(dw_->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, 4000, 100, &l))) return 0;
    l->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    return m.widthIncludingTrailingWhitespace;
}

static float TextHeight(IDWriteFactory* dw, const std::wstring& s, IDWriteTextFormat* f, float width) {
    ComPtr<IDWriteTextLayout> l;
    if (s.empty() || !f || FAILED(dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, std::max(10.f, width), 1000, &l))) return 0;
    DWRITE_TEXT_METRICS m{};
    l->GetMetrics(&m);
    return m.height;
}

// A card's title is one line, or two where a narrow window leaves it too little room.
float Window::TitleHeight(int lc, float textW) const {
    return std::max(20.f, TextHeight(dw_.Get(), ctls[lc].label, bodyWrap_.Get(), textW - (HasDot(lc) ? 14 : 0) - NewMarkWidth(NewMark(lc))));
}

static std::wstring NewMarkText(int mark) { return mark < 0 ? L"New" : std::to_wstring(mark) + L" new"; }

float Window::NewMarkWidth(int mark) const {
    return mark ? 10 + TextWidth(NewMarkText(mark), badge_.Get()) + 14 : 0;
}

void Window::Layout() {
    if (!dw_ || pages_.empty()) return;
    // Left pane
    float y = kNavTop;
    for (auto& c : ctls) {
        if (c.page != -1) continue;
        switch (c.kind) {
        case Kind::Combo: c.box = { kPad, 42, kPaneW - kPad, 42 + kCtlH }; break;
        case Kind::NavItem:
            if (!c.visible) { c.box = {}; break; }   // the Debug page outside debug mode
            if (c.owner == kGeneralPage) y += kNavLine;
            c.box = { 8, y, kPaneW - 8, y + kNavH }; y += kNavH + kNavGap; break;
        case Kind::Static:
            if (c.action == kFileNote) {   // the Overlook.ini note, above the debug strip: as tall as its text
                const float bottom = h_ - (debug_ ? kFooterH : 0);
                fileNoteH_ = !c.visible ? 0 : std::ceil(TextHeight(dw_.Get(), c.label, caption_.Get(), w_ - 24 - kPaneW - kCautionText)) + 20;
                c.box = c.visible ? D2D1_RECT_F{ kPaneW, bottom - fileNoteH_, w_, bottom } : D2D1_RECT_F{};
                break;
            }
            // the DEBUG MODE badge, bottom-left of the content area
            c.box = { kPaneW + 6, h_ - kFooterH + 5, kPaneW + 6 + TextWidth(L"DEBUG MODE", badge_.Get()) + 40, h_ - 5 };
            break;
        case Kind::Button: c.box = { kPad, h_ - 96, kPad + TextWidth(c.label, body_.Get()) + 52, h_ - 96 + kCtlH }; break;
        case Kind::Link:
            if (c.look == LinkLook::Crumb) {   // the parent's name at the start of a sub-page's title
                c.box = c.visible ? D2D1_RECT_F{ ColLeft() + 2, 14, ColLeft() + 2 + TextWidth(c.label, title_.Get()) + 4, kTitleH - 14 } : D2D1_RECT_F{};
                break;
            }
            if (c.look == LinkLook::Title) {   // at the right of the title, while the page has something new and there is room
                const float w = TextWidth(c.label, body_.Get()) + 4;
                const float title = (sub_ >= 0 ? ctls[crumb_].box.right + 40 : ColLeft() + 2) + TextWidth(Cur().name, title_.Get());
                std::vector<int> some;
                AddNew(pages_[page_], 0, some);
                c.visible = !some.empty() && title + 16 + w <= ColRight();
                c.box = c.visible ? D2D1_RECT_F{ ColRight() - w, 29, ColRight(), 57 } : D2D1_RECT_F{};
                break;
            }
            c.box = { kPad, h_ - 50, kPad + TextWidth(c.label, body_.Get()) + 26, h_ - 22 };
            break;
        default: break;
        }
    }
    ApplyCollapse();
    for (auto& p : pages_) LayoutPage(p);
    for (auto& p : subs_) LayoutPage(p);
    const D2D1_RECT_F cr = ContentRect();
    scrollMax_ = std::max(0.f, Cur().height - (cr.bottom - cr.top));
    scroll_ = std::clamp(scroll_, 0.f, scrollMax_);
    CheckPreviewSize();
    for (int k : liveNotes_) UiaRaiseLive(*this, k);
    liveNotes_.clear();
}

void Window::LayoutPage(Page& p) {
    const float x0 = ColLeft(), x1 = ColRight();
    float y = 0;
    bool first = true, afterPreview = false;
    int curGroup = 0;   // the expander whose card is open: its header and rows share one rounded card
    auto isOpen = [&](int id) { for (auto& h : p.items) if (h.expId == id) return h.expanded; return true; };
    auto hasKids = [&](int id) { for (auto& h : p.items) if (h.inExp == id) return true; return false; };
    for (auto& it : p.items) {
        it.rc = {};
        it.grp = {};
        it.extraH = 0;
        const bool gapAfterPreview = afterPreview;
        afterPreview = false;
        if (curGroup && it.inExp != curGroup) { y += kCardGap; curGroup = 0; }   // the card ended
        if (it.inExp && !isOpen(it.inExp)) {   // inside a closed expander: nothing to lay out
            for (int i : it.ctls) ctls[i].box = ctls[i].card = {};
            continue;
        }
        const bool child = it.inExp != 0;
        if (!it.header.empty()) {
            y += first || gapAfterPreview ? 0 : 22;
            it.rc = { x0 + 2, y, x1, y + 24 };
            y += 30;
            first = false;
            continue;
        }
        if (it.ctls.empty()) {   // note
            if (child) {   // a paragraph inside an expander: the text column, padded
                const float th = TextHeight(dw_.Get(), it.note, caption_.Get(), x1 - x0 - kIconCol - kPad);
                it.rc = { x0, y, x1, y + th + 24 };
                y += th + 24;
                first = false;
                continue;
            }
            std::wstring text = it.note;
            if (it.noteKind == kCityEmpty) {
                std::wstring city;
                for (auto& c : ctls) if (c.key == L"WeatherCity") city = Trim(c.value);
                text = city.empty() ? L"The weather line is off until you set a city." : L"";
            } else if (it.noteKind == kEffectsCity) {   // effects on, following the real weather, but no city
                std::wstring city, force;
                bool on = false;
                for (auto& c : ctls) {
                    if (c.key == L"WeatherCity") city = Trim(c.value);
                    else if (c.key == L"WeatherEffectsForce") force = Trim(c.value);
                    else if (c.key == L"WeatherEffects") on = ParseBool(c.value, ParseBool(c.defValue, false));
                }
                text = on && city.empty() && force.empty()
                    ? L"Effects follow the city's weather: set a city on the Weather page, or pick an effect under Effect." : L"";
            } else if (it.noteKind == kMonitorSpec) {
                std::wstring spec;
                doc_.Get(L"Clock", L"Monitor", spec);
                text = L"The same switches as in the tray menu.";
                if (!spec.empty() && _wcsicmp(spec.c_str(), L"all") != 0)
                    text += L" Monitor=" + spec + L" in Overlook.ini picks which monitors are listed.";
            } else if (it.noteKind == kFaint) {
                bool adapt = true;
                for (auto& c : ctls) if (c.key == L"AdaptiveLegibility") adapt = ParseBool(c.value, true);
                text.clear();
                if (PreviewIsDesktop() && prev_.faintClock)
                    text = L"The clock is hard to read on this wallpaper at this opacity. Raise Opacity to make it clearer.";
                else if (PreviewIsDesktop() && prev_.faintLines)
                    text = std::wstring(L"The weather and now-playing lines are hard to read on this wallpaper at this opacity. ") +
                           (adapt ? L"Raise Opacity to make them clearer." : L"Raise them, or turn on Adapt to busy wallpapers under Shadow.");
            } else if (it.noteKind == kEffectForced || it.noteKind == kDebugForced) {
                // A forced effect, by its name in the Effect list; and the debug menu's simulated weather.
                std::wstring force, sim, name;
                bool on = false, debug = false;
                for (auto& c : ctls) {
                    if (c.key == L"WeatherEffectsForce") {
                        force = Trim(c.value);
                        for (auto& o : c.options) if (!force.empty() && _wcsicmp(o.value.c_str(), force.c_str()) == 0) name = o.label;
                    } else if (c.key == L"DebugWeatherCode") sim = Trim(c.value);
                    else if (c.key == L"WeatherEffects") on = ParseBool(c.value, ParseBool(c.defValue, false));
                    else if (c.key == L"DebugMode") debug = ParseBool(c.value, false);
                }
                text.clear();
                if (!name.empty() && on && it.noteKind == kEffectForced)
                    text = debug && !sim.empty()
                        ? L"Forced: " + name + L". While debug mode is on, Simulate weather on the Debug page shows instead."
                        : L"Forced: the clock shows " + name + L" and ignores the real weather, until Effect is set back to "
                          L"The real weather. The tray menu can turn it off too.";
                else if (!name.empty() && sim.empty() && it.noteKind == kDebugForced)
                    text = L"Weather › Effects has Effect set to " + name + L", so that is what shows. Pick a weather here "
                           L"to try another one, or set Effect back to The real weather.";
            }
            if (it.noteKind == kAbout) {   // app tile, name, version and what it is
                it.rc = { x0 + 2, y, x1, y + std::max(64.f, 44 + TextHeight(dw_.Get(), kTagline, bodyWrap_.Get(), x1 - x0 - 2 - 64)) };
                y = it.rc.bottom + 22;
                first = false;
                continue;
            }
            if (it.noteKind == kPreview) {   // the live preview's frame (Stage C draws into it)
                it.rc = { x0, y, x1, y + 262 };
                PrevGeo g;   // (a narrow window has a smaller frame: no empty space above it)
                if (PreviewGeo(it.rc, g)) it.rc.bottom = y + std::min(262.f, g.bezel.bottom - g.bezel.top + 8);
                y = it.rc.bottom + 26;
                first = false;
                afterPreview = true;
                continue;
            }
            if (it.noteKind != kStatic && it.note != text && !text.empty() && uia && &p == &Cur())   // a live note, on the page shown, that changed its text
                liveNotes_.push_back(UiaItemKey(&p >= subs_.data() && &p < subs_.data() + subs_.size(),
                                                (int)(&p >= subs_.data() && &p < subs_.data() + subs_.size() ? &p - subs_.data() : &p - pages_.data()),
                                                (size_t)(&it - p.items.data())));
            it.note = it.noteKind == kStatic ? it.note : text;
            if (text.empty()) continue;
            if (IsCaution(it.noteKind)) {   // a caution box: glyph, then the text
                const float th = TextHeight(dw_.Get(), text, caption_.Get(), x1 - x0 - kCautionText - kPad);
                y -= kCardGap - 4;   // (tucked under the row it is about)
                it.rc = { x0, y, x1, y + th + 20 };
                y += th + 20 + 12;
                first = false;
                continue;
            }
            const float th = TextHeight(dw_.Get(), text, caption_.Get(), x1 - x0 - 4);
            it.rc = { x0 + 2, y, x1, y + th };
            y += th + 10;
            first = false;
            continue;
        }
        if (ctls[it.ctls[0]].action == kZipDigest && !ctls[it.ctls.back()].visible) {   // no hash to show: no row
            for (int i : it.ctls) ctls[i].box = {};
            it.rc = {};
            continue;
        }
        const LinkLook look = ctls[it.ctls[0]].kind == Kind::Link ? ctls[it.ctls[0]].look : LinkLook::Inline;
        if (look == LinkLook::Footer) {   // "Every setting explained": a glyph and a link, under the cards
            Ctl& c = ctls[it.ctls[0]];
            y += 22 - kCardGap;
            c.box = { x0 + 2, y, x0 + 2 + 28 + TextWidth(c.label, body_.Get()) + 8, y + kCtlH };
            c.card = c.box;
            it.rc = c.box;
            y += kCtlH;
            first = false;
            continue;
        }
        if (look == LinkLook::Line) {   // "In Windows:" and its links, on as many lines as they need
            y += 14;
            const float left = x0 + 2, start = left + TextWidth(it.note, body_.Get()) + 10;
            float x = start, top = y;
            for (int i : it.ctls) {
                Ctl& c = ctls[i];
                const float w = TextWidth(c.label, body_.Get()) + 28;
                if (x > start && x + w > x1) { x = start; y += 28; }
                c.box = c.card = { x, y, x + w, y + 28 };
                x += w + 8;
            }
            y += 28;
            it.rc = { left, top, x1, y };
            first = false;
            continue;
        }
        if (look == LinkLook::Card) {   // a whole card that opens something: icon, title, line under it, glyph at the end
            Ctl& c = ctls[it.ctls[0]];
            const float textW = (x1 - x0) - kIconCol - kPad - 16 - 16;
            const float descH = TextHeight(dw_.Get(), c.desc, caption_.Get(), textW);
            const float h = std::max(c.desc.empty() ? 48.f : 62.f, 22 + 20 + descH);
            c.box = c.card = it.rc = { x0, y, x1, y + h };
            y += h + kCardGap;
            first = false;
            continue;
        }
        // A row: controls right-aligned, label and description on the left, a Reset in a strip below. An
        // expander's header ends with its chevron; a row inside an expander has no icon and lines up with
        // the header's controls (the chevron's column stays empty).
        int labelOwner = -1, mainCtl = -1, resetCtl = -1, chevCtl = -1;
        for (int i : it.ctls) {
            if (ctls[i].kind == Kind::Reset) { resetCtl = i; continue; }
            if (ctls[i].kind == Kind::Chevron) { chevCtl = i; continue; }
            if (labelOwner < 0) labelOwner = i;
            mainCtl = i;
        }
        if (labelOwner < 0) labelOwner = mainCtl = chevCtl;   // a header with only a title and a chevron
        const float rightPad = kPad + (child ? 40.f : 0.f);
        float xr = x1 - rightPad;
        float ctlsW = 0;
        std::vector<float> widths(it.ctls.size(), 0);
        for (size_t k = 0; k < it.ctls.size(); ++k) {
            Ctl& c = ctls[it.ctls[k]];
            float w = 0;
            if (c.visible && c.kind != Kind::Reset) {
                switch (c.kind) {
                case Kind::Toggle: w = 40; break;
                case Kind::Slider: w = 200; break;
                case Kind::Edit: case Kind::EditCombo: w = c.boxWidth > 0 ? (float)c.boxWidth : 240; break;
                case Kind::Combo: w = c.boxWidth > 0 ? (float)c.boxWidth : 200; break;
                case Kind::Color: w = kCtlH; break;
                case Kind::Button: w = TextWidth(c.label, body_.Get()) + 24; break;
                case Kind::Link: w = TextWidth(c.label, body_.Get()) + 30; break;
                case Kind::Chevron: w = kCtlH; break;
                default: break;
                }
            }
            widths[k] = w;
            if (w > 0) ctlsW += w + 8;
        }
        // On/Off and slider value text sit to the left of their control.
        const Ctl& main = ctls[mainCtl];
        if (main.kind == Kind::Toggle) ctlsW += 40;
        if (main.kind == Kind::Slider) ctlsW += 80;
        const float textL = x0 + (it.icon || it.iconText || child ? kIconCol : kPad);
        // At the window's minimum width the icon column leaves the title little room: narrow the row's
        // slider or box (not below 120 DIPs) until the text column has about 150.
        float room = x1 - textL - rightPad - ctlsW - 16 - 150;
        for (size_t k = 0; k < it.ctls.size() && room < 0; ++k) {
            const Kind kd = ctls[it.ctls[k]].kind;
            if (widths[k] <= 0 || (kd != Kind::Slider && kd != Kind::Combo && kd != Kind::Edit && kd != Kind::EditCombo)) continue;
            const float cut = std::min(-room, std::max(0.f, widths[k] - 120));
            widths[k] -= cut; ctlsW -= cut; room += cut;
        }
        const float textW = x1 - textL - rightPad - ctlsW - 16;
        ctls[labelOwner].tagged = SharedHere(ctls[labelOwner]) &&   // (no room for the tag: the line under the title says it)
            TextWidth(ctls[labelOwner].label, body_.Get()) + NewMarkWidth(NewMark(labelOwner)) + 10 + TextWidth(kTagText, caption_.Get()) + 16 <= textW;
        const std::wstring shown = ShownDesc(labelOwner);
        const float descH = TextHeight(dw_.Get(), shown, caption_.Get(), textW);
        const float topH = std::max(shown.empty() ? 48.f : 62.f, 22 + TitleHeight(labelOwner, textW) + descH);
        // The bottom strip (an override's "Only on ..." / "... keeps its own") and its button.
        const std::wstring strip = StripText(it);
        float stripH = 0, resetW = 0;
        if (!strip.empty()) {
            resetW = TextWidth(ctls[resetCtl].label, body_.Get()) + 24;
            stripH = std::max(44.f, TextHeight(dw_.Get(), strip, caption_.Get(), x1 - textL - kPad - resetW - 12) + 16);
        }
        it.extraH = stripH;
        const D2D1_RECT_F card{ x0, y, x1, y + topH + stripH };
        const D2D1_RECT_F top{ x0, y, x1, y + topH };
        const float cy = y + topH / 2;
        for (size_t k = it.ctls.size(); k-- > 0;) {
            Ctl& c = ctls[it.ctls[k]];
            if (c.kind == Kind::Reset) {
                c.card = card;
                if (strip.empty()) { c.box = {}; continue; }
                const float sy = y + topH + stripH / 2;
                c.box = { x1 - kPad - resetW, sy - 14, x1 - kPad, sy + 14 };
                continue;
            }
            c.card = top;   // (the click-anywhere area of a toggle's card: not the strip)
            if (widths[k] <= 0) { c.box = {}; continue; }
            float hh = kCtlH / 2;
            if (c.kind == Kind::Toggle) hh = 10;
            if (c.kind == Kind::Slider) hh = 10;
            c.box = { xr - widths[k], cy - hh, xr, cy + hh };
            xr -= widths[k] + 8;
            if (it.ctls[k] == mainCtl && c.kind == Kind::Toggle) xr -= 40;
            if (it.ctls[k] == mainCtl && c.kind == Kind::Slider) xr -= 80;
        }
        it.rc = card;
        y += topH + stripH;
        if (it.expId && it.expanded && hasKids(it.expId)) curGroup = it.expId;   // its rows follow in the same card
        else if (!child) y += kCardGap;
        first = false;
    }
    if (curGroup) y += kCardGap;
    // An open expander: one rounded card from its header to its last row.
    for (auto& h : p.items) {
        if (!h.expId || Empty(h.rc)) continue;
        D2D1_RECT_F g = h.rc;
        bool any = false;
        for (auto& c : p.items) if (c.inExp == h.expId && !Empty(c.rc)) { g.bottom = std::max(g.bottom, c.rc.bottom); any = true; }
        if (!any) continue;
        h.grp = g;
        for (auto& c : p.items) if (c.inExp == h.expId && !Empty(c.rc)) c.grp = g;
    }
    p.height = y + 24;
}

// ================================================================== drawing

void Window::Invalidate() { if (hwnd) InvalidateRect(hwnd, nullptr, FALSE); }

// The mark of something new, at `left` and centred on cy: beside a setting, or a page or card with new ones inside.
void Window::DrawNewMark(int mark, float left, float cy, bool selected) {
    if (!mark) return;
    // (The links' green, a little nearer the text's colour: 4.5:1 or more on the tint, also on the selected page.)
    const D2D1_COLOR_F c = !t_.contrast ? Mix(t_.link, t_.text, 0.3f) : selected ? t_.onAccent : t_.text;
    const D2D1_RECT_F r{ left, cy - 9, left + NewMarkWidth(mark) - 10, cy + 9 };
    if (t_.contrast) StrokeRound(r, 9, c);
    else FillRound(r, 9, Faded(t_.accent, t_.dark ? 0.2f : 0.12f));
    DrawText(NewMarkText(mark), badge_.Get(), r, c, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void Window::DrawText(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, const D2D1_COLOR_F& c,
                      DWRITE_TEXT_ALIGNMENT a, bool center) {
    if (!f || s.empty()) return;
    f->SetTextAlignment(a);
    f->SetParagraphAlignment(center ? DWRITE_PARAGRAPH_ALIGNMENT_CENTER : DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    brush_->SetColor(c);
    rt_->DrawTextW(s.c_str(), (UINT32)s.size(), f, rc, brush_.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Window::FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c) {
    brush_->SetColor(c);
    const D2D1_RECT_F s{ Snap(r.left), Snap(r.top), Snap(r.right), Snap(r.bottom) };
    rt_->FillRoundedRectangle(D2D1::RoundedRect(s, radius, radius), brush_.Get());
}

// A border of `px` physical pixels inside r, on whole pixels.
void Window::StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c, float px) {
    brush_->SetColor(c);
    const float w = px / scale_, h = w / 2;
    const D2D1_RECT_F s{ Snap(r.left) + h, Snap(r.top) + h, Snap(r.right) - h, Snap(r.bottom) - h };
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(s, std::max(0.f, radius - h), std::max(0.f, radius - h)), brush_.Get(), w);
}

// The drawn card icons, in the style of Segoe Fluent Icons at 20 DIPs: 1-DIP round-ended lines, a second tone as the
// colour at lower alpha. Shapes are laid out within about 2.5 to 17.5 and scaled by k about the centre, so their ink is
// as big as the glyphs' (the lines stay 1 DIP).
void Window::DrawIcon(wchar_t kind, float x, float y, const D2D1_COLOR_F& c) {
    if (!d2d_ || !rt_) return;
    ComPtr<ID2D1StrokeStyle> round;
    d2d_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                        D2D1_LINE_JOIN_ROUND), nullptr, 0, &round);
    const float w = 1, k = 1.2f;
    auto P = [&](float px, float py) { return D2D1::Point2F(x + 10 + (px - 10) * k, y + 10 + (py - 10) * k); };
    auto R = [&](float l, float t, float r, float b) { const auto a = P(l, t), z = P(r, b); return D2D1::RectF(a.x, a.y, z.x, z.y); };
    auto tone = [&](float a) { D2D1_COLOR_F k = c; k.a *= a; brush_->SetColor(k); };
    auto line = [&](float x0, float y0, float x1, float y1, float width = 1, float a = 1) {
        tone(a);
        rt_->DrawLine(P(x0, y0), P(x1, y1), brush_.Get(), width, round.Get());
    };
    auto ellipse = [&](float cx, float cy, float rad) {
        ComPtr<ID2D1EllipseGeometry> g;
        d2d_->CreateEllipseGeometry(D2D1::Ellipse(P(cx, cy), rad * k, rad * k), &g);
        return g;
    };
    auto rect = [&](float l, float t, float r, float b, float rad) {
        ComPtr<ID2D1RoundedRectangleGeometry> g;
        d2d_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(R(l, t, r, b), rad * k, rad * k), &g);
        return g;
    };
    // Two shapes as one outline (union) or one minus the other (exclude).
    auto combine = [&](ID2D1Geometry* a, ID2D1Geometry* b, D2D1_COMBINE_MODE mode) {
        ComPtr<ID2D1PathGeometry> out;
        ComPtr<ID2D1GeometrySink> sink;
        if (!a || !b || FAILED(d2d_->CreatePathGeometry(&out)) || FAILED(out->Open(&sink))) return ComPtr<ID2D1PathGeometry>();
        a->CombineWithGeometry(b, mode, nullptr, D2D1_DEFAULT_FLATTENING_TOLERANCE / 4, sink.Get());
        sink->Close();
        return out;
    };
    auto stroke = [&](ID2D1Geometry* g, float a = 1) { if (g) { tone(a); rt_->DrawGeometry(g, brush_.Get(), w, round.Get()); } };
    auto fill = [&](ID2D1Geometry* g, float a = 1) { if (g) { tone(a); rt_->FillGeometry(g, brush_.Get()); } };

    // Shared parts: the cloud (s times its size about its centre, then shifted down by dy) and a screen on its stand.
    auto cloud = [&](float dy, float s = 1) {
        auto X = [&](float v) { return 10.5f + (v - 10.5f) * s; };
        auto Y = [&](float v) { return 8.75f + (v - 8.75f) * s + dy; };
        auto top = combine(ellipse(X(7), Y(10.5f), 2.5f * s).Get(), ellipse(X(10.5f), Y(8), 3.5f * s).Get(), D2D1_COMBINE_MODE_UNION);
        auto right = combine(top.Get(), ellipse(X(14), Y(10.5f), 2.5f * s).Get(), D2D1_COMBINE_MODE_UNION);
        stroke(combine(right.Get(), rect(X(7), Y(10.5f), X(14), Y(13), 0).Get(), D2D1_COMBINE_MODE_UNION).Get());
    };
    auto screen = [&]() {
        stroke(rect(2.5f, 3.5f, 17.5f, 14.5f, 1.5f).Get());
        line(7.5f, 17, 12.5f, 17);
    };

    switch (kind) {
    case kIcoOpacity: {   // a square whose checkerboard fades to the right: what shows through
        const float cell = 3.5f;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                if ((i + j) % 2 == 0) {
                    tone(1 - i * 0.25f);
                    rt_->FillRectangle(R(3 + i * cell, 3 + j * cell, 3 + (i + 1) * cell, 3 + (j + 1) * cell), brush_.Get());
                }
        stroke(rect(3, 3, 17, 17, 1.5f).Get());
        break;
    }
    case kIcoSecondaryOpacity: {   // the time as a solid bar, the lines under it fainter
        tone(1);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(R(3, 4, 17, 8.5f), 1.5f * k, 1.5f * k), brush_.Get());
        line(5, 12, 15, 12, 1.5f, 0.45f);
        line(6.5f, 15.5f, 13.5f, 15.5f, 1.5f, 0.45f);
        break;
    }
    case kIcoShadow: {   // a circle, and the crescent of its shadow down and to the right
        fill(combine(ellipse(11.5f, 11.5f, 5.5f).Get(), ellipse(8.5f, 8.5f, 6.25f).Get(), D2D1_COMBINE_MODE_EXCLUDE).Get(), 0.45f);
        stroke(ellipse(8.5f, 8.5f, 5.5f).Get());
        break;
    }
    case kIcoCloud:   // the weather line: the cloud alone, larger and centred
        cloud(1.25f, 1.3f);
        break;
    case kIcoLightning: {   // the cloud with a bolt under it
        cloud(0);
        ComPtr<ID2D1PathGeometry> bolt;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d_->CreatePathGeometry(&bolt)) && SUCCEEDED(bolt->Open(&s))) {
            s->BeginFigure(P(11.5f, 13.5f), D2D1_FIGURE_BEGIN_HOLLOW);
            const D2D1_POINT_2F pts[] = { P(9.25f, 16), P(11.25f, 16), P(9, 18.5f) };
            s->AddLines(pts, ARRAYSIZE(pts));
            s->EndFigure(D2D1_FIGURE_END_OPEN);
            s->Close();
            stroke(bolt.Get());
        }
        break;
    }
    case kIcoPin: {   // a map pin
        ComPtr<ID2D1PathGeometry> pin;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d_->CreatePathGeometry(&pin)) && SUCCEEDED(pin->Open(&s))) {
            s->BeginFigure(P(10, 17.5f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddBezier(D2D1::BezierSegment(P(8, 14.5f), P(5, 11.5f), P(5, 7.5f)));
            s->AddArc(D2D1::ArcSegment(P(10, 2.5f), D2D1::SizeF(5 * k, 5 * k), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            s->AddArc(D2D1::ArcSegment(P(15, 7.5f), D2D1::SizeF(5 * k, 5 * k), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            s->AddBezier(D2D1::BezierSegment(P(15, 11.5f), P(12, 14.5f), P(10, 17.5f)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            s->Close();
            stroke(pin.Get());
        }
        stroke(ellipse(10, 7.5f, 1.75f).Get());
        break;
    }
    case kIcoMonitor:   // a clock's monitor: the screen of Position, without the clock
        screen();
        break;
    case kIcoPixelShift:   // a square, and the fainter copy it moves to
        stroke(rect(6, 6, 17, 17, 1.5f).Get(), 0.45f);
        stroke(rect(3, 3, 14, 14, 1.5f).Get());
        break;
    case kIcoBusy: {   // a busy picture (fainter hatching) with the clock solid over it
        const auto in = R(3.5f, 4.5f, 16.5f, 15.5f);
        rt_->PushAxisAlignedClip(in, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        for (float d = 6; d <= 32; d += 3.25f) line(d - 13, 17, d, 4, 1, 0.45f);
        rt_->PopAxisAlignedClip();
        stroke(rect(2.5f, 3.5f, 17.5f, 16.5f, 1.5f).Get());
        tone(1);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(R(5.5f, 8.5f, 14.5f, 11.5f), k, k), brush_.Get());
        break;
    }
    case kIcoWeatherFx: {   // a cloud with rain falling from it
        cloud(0);
        line(8, 15.5f, 7, 17.5f);
        line(11, 15.5f, 10, 17.5f);
        line(14, 15.5f, 13, 17.5f);
        break;
    }
    case kIcoPosition: {   // the screen with the clock in its middle
        screen();
        tone(1);
        rt_->FillRoundedRectangle(D2D1::RoundedRect(R(7, 7, 13, 9.5f), k, k), brush_.Get());
        break;
    }
    case kIcoTint: {   // a drop, half full of colour
        ComPtr<ID2D1PathGeometry> drop;
        ComPtr<ID2D1GeometrySink> s;
        if (SUCCEEDED(d2d_->CreatePathGeometry(&drop)) && SUCCEEDED(drop->Open(&s))) {
            s->BeginFigure(P(10, 2.5f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddBezier(D2D1::BezierSegment(P(12, 5.5f), P(15, 8.5f), P(15, 12.5f)));
            s->AddArc(D2D1::ArcSegment(P(10, 17.5f), D2D1::SizeF(5 * k, 5 * k), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            s->AddArc(D2D1::ArcSegment(P(5, 12.5f), D2D1::SizeF(5 * k, 5 * k), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            s->AddBezier(D2D1::BezierSegment(P(5, 8.5f), P(8, 5.5f), P(10, 2.5f)));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            s->Close();
            fill(combine(drop.Get(), rect(0, 11, 20, 20, 0).Get(), D2D1_COMBINE_MODE_INTERSECT).Get(), 0.45f);
            stroke(drop.Get());
        }
        break;
    }
    case kIcoUnits: {   // a thermometer with a scale
        stroke(combine(rect(8, 2.5f, 12, 13, 2).Get(), ellipse(10, 14.5f, 3.5f).Get(), D2D1_COMBINE_MODE_UNION).Get());
        fill(ellipse(10, 14.5f, 1.75f).Get());
        line(10, 6, 10, 14, 1.5f);
        line(14.5f, 5, 16.5f, 5);
        line(14.5f, 8, 16.5f, 8);
        break;
    }
    default: break;
    }
}

void Window::FocusRing(const D2D1_RECT_F& r, float radius) {
    StrokeRound(Inflate(r, 3, 3), radius + 3, t_.focus, std::max(2.f, std::round(2 * scale_)));
}

// One frame into rt_ (between BeginDraw and EndDraw). With Mica the target is premultiplied and starts
// transparent, and text is grayscale (ClearType needs an opaque background); otherwise it is opaque.
void Window::DrawFrame() {
    rt_->SetDpi(dpi_, dpi_);
    rt_->SetTextAntialiasMode(mica_ || shot_ || animT0_ ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE : D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    rt_->Clear(mica_ ? D2D1::ColorF(0, 0, 0, 0) : t_.bg);
    DrawContent();
    DrawPane();
    DrawPopup();
}

void Window::Paint() {
    if (!CreateTarget()) return;
    SyncHover();
    SyncBusy();
    TickMotion();
    rt_->BeginDraw();
    DrawFrame();
    if (rt_->EndDraw() == D2DERR_RECREATE_TARGET) { ResetTarget(); Invalidate(); }
    if (edit_ && editing_ >= 0) RedrawWindow(edit_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    // A page transition runs: paint again. EndDraw waits for the display's refresh, so this paces itself
    // to the monitor's rate; the last frame (no transform) ends it.
    float dx, dy, op;
    if (animT0_) { if (PageAnim(dx, dy, op)) Invalidate(); else { animT0_ = 0; Invalidate(); } }
    if (AnyMoving()) Invalidate();   // (the frame that finds nothing moving has drawn everything at rest)
    else if (busyOn_ && busySpins_) SetTimer(hwnd, TIMER_SPIN, 16, nullptr);   // the ring alone: 60 frames a second will do
}

void Window::DrawPane() {
    DrawText(L"Settings for", caption_.Get(), { kPad + 2, 16, kPaneW - kPad, 38 }, t_.text2);
    for (size_t i = 0; i < ctls.size(); ++i) {
        if (ctls[i].page != -1) continue;
        if (ctls[i].kind == Kind::NavItem && ctls[i].owner == kGeneralPage) {   // above it: the pages that go by monitor
            const float y = Snap(ctls[i].box.top - (kNavLine + kNavGap) / 2) + 0.5f / scale_;
            brush_->SetColor(t_.divider);
            rt_->DrawLine({ kPad, y }, { kPaneW - kPad, y }, brush_.Get(), 1 / scale_);
        }
        DrawCtl((int)i, false);
    }
    float top, bottom;
    if (NavMarker(top, bottom)) FillRound({ 8, top, 11, bottom }, 1.5f, t_.contrast ? t_.onAccent : t_.accent);
}

// The row's title owner: its first control that isn't a Reset or a chevron (a header with only a title: the chevron).
int Window::RowOwner(const Item& it) const {
    for (int i : it.ctls) if (ctls[i].kind != Kind::Reset && ctls[i].kind != Kind::Chevron) return i;
    for (int i : it.ctls) if (ctls[i].kind == Kind::Chevron) return i;
    return it.ctls[0];
}

// A card that lights up under the mouse: a switch's, or a header that is only a title and a chevron. A card that
// opens a sub-page lights up with its chevron, which is what the mouse finds on it.
float Window::RowHover(int lc) const {
    const Ctl& c = ctls[lc];
    float h = c.enabled && (c.kind == Kind::Toggle || (c.kind == Kind::Chevron && c.cardHit)) ? Hover(lc) : 0.f;
    if (const int sub = SubChevron(lc); sub >= 0 && sub != lc) h = std::max(h, Hover(sub));
    return h;
}

// An open expander is one rounded card: the header, then its rows on a slightly different fill with a
// divider above each, then the outline over all of it.
void Window::DrawGroup(const Page& p, const Item& h, float dy) {
    D2D1_RECT_F g = h.grp; g.top += dy; g.bottom += dy;
    D2D1_RECT_F hr = h.rc; hr.top += dy; hr.bottom += dy;
    D2D1_COLOR_F ov = t_.cardHover;   // the hover lightening, on top of the card (translucent with Mica)
    if (mica_) ov.a = std::max(0.f, t_.cardHover.a - t_.card.a);
    FillRound(g, 6, t_.card);
    if (const float lit = RowHover(RowOwner(h)); lit > 0) {
        rt_->PushAxisAlignedClip(hr, D2D1_ANTIALIAS_MODE_ALIASED);
        FillRound({ hr.left, hr.top, hr.right, hr.bottom + 8 }, 6, Faded(ov, lit));
        rt_->PopAxisAlignedClip();
    }
    ComPtr<ID2D1RoundedRectangleGeometry> geo;
    const D2D1_RECT_F s{ Snap(g.left), Snap(g.top), Snap(g.right), Snap(g.bottom) };
    const bool layer = d2d_ && SUCCEEDED(d2d_->CreateRoundedRectangleGeometry(D2D1::RoundedRect(s, 6, 6), &geo));
    if (layer) rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), geo.Get()), nullptr);
    for (auto& c : p.items) {
        if (c.inExp != h.expId || Empty(c.rc)) continue;
        D2D1_RECT_F r = c.rc; r.top += dy; r.bottom += dy;
        brush_->SetColor(t_.subRow);
        rt_->FillRectangle({ Snap(r.left), Snap(r.top), Snap(r.right), Snap(r.bottom) }, brush_.Get());
        if (const float lit = c.ctls.empty() ? 0.f : RowHover(RowOwner(c)); lit > 0) {
            brush_->SetColor(Faded(ov, lit));
            rt_->FillRectangle({ Snap(r.left), Snap(r.top), Snap(r.right), Snap(r.bottom - c.extraH) }, brush_.Get());
        }
        brush_->SetColor(t_.divider);
        const float ly = Snap(r.top) + 0.5f / scale_;
        rt_->DrawLine({ r.left, ly }, { r.right, ly }, brush_.Get(), 1 / scale_);
    }
    if (layer) rt_->PopLayer();
    StrokeRound(g, 6, t_.cardStroke);
}

void Window::DrawContent() {
    const Page& p = Cur();
    const D2D1_RECT_F cr = ContentRect();
    const float titleR = ctls[allSeen_].visible ? ctls[allSeen_].box.left - 12 : ColRight();
    if (sub_ < 0) {
        DrawText(p.name, title_.Get(), { ColLeft() + 2, 14, titleR, kTitleH - 14 }, t_.text);
    } else {   // "Weather > Effects": the parent's name is the breadcrumb control, drawn with the pane
        const float sx = ctls[crumb_].box.right + 10;
        const wchar_t sep[2] = { 0xE76C, 0 };
        DrawText(sep, icon_.Get(), { sx, 14, sx + 20, kTitleH - 14 }, t_.text2, DWRITE_TEXT_ALIGNMENT_CENTER);
        DrawText(p.name, title_.Get(), { sx + 30, 14, titleR, kTitleH - 14 }, t_.text);
    }
    float adx = 0, ady = 0, aop = 1;   // a page transition: the rows move and fade as one, inside the content area
    const bool anim = PageAnim(adx, ady, aop);
    if (anim) {
        rt_->PushAxisAlignedClip(cr, D2D1_ANTIALIAS_MODE_ALIASED);
        rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             D2D1::IdentityMatrix(), aop), nullptr);
        rt_->SetTransform(D2D1::Matrix3x2F::Translation(adx, ady));
    }
    rt_->PushAxisAlignedClip(cr, D2D1_ANTIALIAS_MODE_ALIASED);
    const float dy = cr.top - scroll_;
    for (auto& it : p.items) {
        if (Empty(it.rc)) continue;
        D2D1_RECT_F r = it.rc; r.top += dy; r.bottom += dy;
        D2D1_RECT_F seen = r;   // (an open expander's header stands for the whole card)
        if (it.expId && !Empty(it.grp)) { seen.top = it.grp.top + dy; seen.bottom = it.grp.bottom + dy; }
        if (seen.bottom < cr.top || seen.top > cr.bottom) continue;
        if (!it.header.empty()) { DrawText(it.header, strong_.Get(), r, t_.text); continue; }
        if (it.noteKind == kAbout) {
            const D2D1_RECT_F tile{ r.left, r.top + 8, r.left + 48, r.top + 56 };
            DrawAppIcon(tile);
            const float tx = r.left + 64;
            DrawText(L"Overlook", name_.Get(), { tx, r.top, r.right, r.top + 26 }, t_.text);
            DrawText(L"Version " OVERLOOK_VERSION_W L"  ·  Made by wallbangz", caption_.Get(), { tx, r.top + 26, r.right, r.top + 42 }, t_.text2,
                     DWRITE_TEXT_ALIGNMENT_LEADING, false);
            DrawText(kTagline, bodyWrap_.Get(), { tx, r.top + 44, r.right, r.bottom + 2 }, t_.text, DWRITE_TEXT_ALIGNMENT_LEADING, false);
            continue;
        }
        if (it.noteKind == kPreview) { DrawPreview(r); continue; }
        if (it.ctls.empty() && IsCaution(it.noteKind)) {
            // Windows' caution colours, as the DEBUG MODE badge: a forced effect is easy to forget.
            const D2D1_COLOR_F fg = t_.contrast ? t_.text : t_.dark ? Rgb(252, 225, 0) : Rgb(157, 93, 0);
            const D2D1_COLOR_F bg = t_.contrast ? t_.bg : t_.dark ? Rgb(67, 53, 25) : Rgb(255, 244, 206);
            FillRound(r, 6, bg);
            StrokeRound(r, 6, fg);
            const wchar_t warn[2] = { 0xE7BA, 0 };
            DrawText(warn, iconSmall_.Get(), { r.left + 16, r.top + 10, r.left + 32, r.top + 26 }, fg);
            DrawText(it.note, caption_.Get(), { r.left + kCautionText, r.top + 10, r.right - kPad, r.bottom - 10 }, t_.text,
                     DWRITE_TEXT_ALIGNMENT_LEADING, false);
            continue;
        }
        if (it.ctls.empty()) {
            if (it.inExp)   // a paragraph inside an expander
                DrawText(it.note, caption_.Get(), { r.left + kIconCol, r.top + 12, r.right - kPad, r.bottom - 12 }, t_.text2,
                         DWRITE_TEXT_ALIGNMENT_LEADING, false);
            else DrawText(it.note, caption_.Get(), r, t_.text2, DWRITE_TEXT_ALIGNMENT_LEADING, false);
            continue;
        }
        if (ctls[it.ctls[0]].kind == Kind::Link && ctls[it.ctls[0]].look != LinkLook::Inline) {   // link card, footer link, a line of links
            if (ctls[it.ctls[0]].look == LinkLook::Line) DrawText(it.note, body_.Get(), { r.left, r.top, r.right, r.top + 28 }, t_.text2);
            for (int i : it.ctls) DrawCtl(i, true);
            continue;
        }
        const int lc = RowOwner(it);
        const Ctl& c = ctls[lc];
        const bool child = it.inExp != 0;
        if (it.expId && !Empty(it.grp)) DrawGroup(p, it, dy);   // the whole open card: fills, dividers, outline
        else if (!child) {
            FillRound(r, 6, Mix(t_.card, t_.cardHover, RowHover(lc)));
            StrokeRound(r, 6, t_.cardStroke);
        }
        // The card above its strip.
        const D2D1_RECT_F top{ r.left, r.top, r.right, r.bottom - it.extraH };
        float boxL = r.right - kPad;   // the leftmost control in the row
        for (int i : it.ctls)
            if (ctls[i].visible && ctls[i].kind != Kind::Reset && !Empty(ctls[i].box)) boxL = std::min(boxL, ctls[i].box.left);
        Kind mainKind = c.kind;   // the last control that isn't the Reset: what sits at the right
        int resetCtl = -1;
        for (int i : it.ctls) { if (ctls[i].kind == Kind::Reset) resetCtl = i; else if (ctls[i].kind != Kind::Chevron) mainKind = ctls[i].kind; }
        const float textR = boxL - (mainKind == Kind::Toggle ? 48 : mainKind == Kind::Slider ? 88 : 16);
        const D2D1_COLOR_F tc = c.enabled ? t_.text : t_.disabled, dc = c.enabled ? t_.text2 : t_.disabled;
        const std::wstring desc = ShownDesc(lc);
        const float textL = r.left + (it.icon || it.iconText || child ? kIconCol : kPad);
        if (it.icon && it.icon < kIcoEnd) {
            DrawIcon(it.icon, r.left + kPad, (top.top + top.bottom) / 2 - 10, tc);
        } else if (it.icon) {
            const wchar_t g[2] = { it.icon, 0 };
            DrawText(g, iconRow_.Get(), { r.left + kPad, top.top, r.left + kPad + 20, top.bottom }, tc, DWRITE_TEXT_ALIGNMENT_CENTER);
        } else if (it.iconText) {   // centred on the glyph column, with room for "AM" (a little wider than 20 DIPs)
            const float cx = r.left + kPad + 10;
            DrawText(it.iconText, iconText_.Get(), { cx - 14, top.top, cx + 14, top.bottom }, tc, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (it.extraH > 0) {   // a divider, then "Only on <monitor>. All monitors: <value>" and the Reset button
            const float ly = Snap(top.bottom);
            brush_->SetColor(t_.divider);
            rt_->DrawLine({ r.left + 1, ly + 0.5f / scale_ }, { r.right - 1, ly + 0.5f / scale_ }, brush_.Get(), 1 / scale_);
            DrawText(StripText(it), caption_.Get(), { textL, ly + 4, resetCtl >= 0 ? ViewRect(resetCtl).left - 12 : r.right - kPad, r.bottom - 4 }, dc,
                     DWRITE_TEXT_ALIGNMENT_LEADING, true);
        }
        // Overridden in this monitor's section: an accent dot before the title.
        float tx = textL;
        const float titleH = TitleHeight(lc, textR - textL);
        const float titleTop = top.top + ((top.bottom - top.top) - (titleH + TextHeight(dw_.Get(), desc, caption_.Get(), textR - textL))) / 2;
        if (HasDot(lc)) {
            brush_->SetColor(t_.accent);
            rt_->FillEllipse(D2D1::Ellipse({ tx + 3, titleTop + 10 }, 3, 3), brush_.Get());
            tx += 14;
        }
        const int mark = NewMark(lc);
        const float markW = NewMarkWidth(mark), titleW = std::min(TextWidth(c.label, body_.Get()), textR - tx - markW);
        DrawText(c.label, bodyWrap_.Get(), { tx, titleTop, textR - markW, titleTop + titleH }, tc);
        DrawNewMark(mark, tx + titleW + 10, titleTop + 10, false);
        if (!desc.empty()) {
            const float descH = TextHeight(dw_.Get(), desc, caption_.Get(), textR - textL);
            DrawText(desc, caption_.Get(), { textL, titleTop + titleH, textR, titleTop + titleH + descH + 2 }, dc,
                     DWRITE_TEXT_ALIGNMENT_LEADING, false);
        }
        if (c.tagged) {   // app-wide, while a monitor is chosen: an outlined tag beside the title
            const float l = tx + titleW + markW + 10, my = titleTop + 10;
            const D2D1_RECT_F tag{ l, my - 9, l + TextWidth(kTagText, caption_.Get()) + 16, my + 9 };
            StrokeRound(tag, 9, t_.contrast ? dc : Faded(dc, 0.5f));
            DrawText(kTagText, caption_.Get(), tag, dc, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        for (int i : it.ctls) if (ctls[i].visible && !Empty(ctls[i].box)) DrawCtl(i, true);
    }
    rt_->PopAxisAlignedClip();
    if (anim) {
        rt_->SetTransform(D2D1::IdentityMatrix());
        rt_->PopLayer();
        rt_->PopAxisAlignedClip();
    }
    // Scroll bar: a thin overlay thumb, wider while the mouse is near it.
    if (scrollMax_ > 0) {
        const float trackH = cr.bottom - cr.top - 8, viewH = cr.bottom - cr.top;
        const float thumbH = std::max(32.f, trackH * viewH / (viewH + scrollMax_));
        const float top = cr.top + 4 + (trackH - thumbH) * (scroll_ / scrollMax_);
        const float wdt = thumbDrag_ ? 6.f : 3 + 3 * Hover(-100);
        FillRound({ w_ - 6 - wdt, top, w_ - 6, top + thumbH }, wdt / 2, t_.text2);
    }
}

// A link that is a whole card: hover and press fill, the icon, title and line under it, and a glyph at the end
// (open in new window for anything outside the window), with the focus ring around the card.
void Window::DrawLinkCard(int i) {
    const Ctl& c = ctls[i];
    const D2D1_RECT_F r = ViewRect(i);
    const bool hot = hot_ == i, pressed = pressed_ == i && hot, focused = focus_ == i && kbdCues_ && HasFocus();
    FillRound(r, 6, pressed ? t_.cardPress : Mix(t_.card, t_.cardHover, Hover(i)));
    StrokeRound(r, 6, t_.cardStroke);
    if (t_.contrast && hot) StrokeRound(r, 6, t_.text);
    const float textL = r.left + kIconCol, textR = r.right - kPad - 16 - 16;
    if (c.icon) {
        const wchar_t g[2] = { c.icon, 0 };
        DrawText(g, iconRow_.Get(), { r.left + kPad, r.top, r.left + kPad + 20, r.bottom }, t_.text, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    if (c.desc.empty()) {
        DrawText(c.label, body_.Get(), { textL, r.top, textR, r.bottom }, t_.text);
    } else {
        const float descH = TextHeight(dw_.Get(), c.desc, caption_.Get(), textR - textL);
        const float top = r.top + ((r.bottom - r.top) - (20 + descH)) / 2;
        DrawText(c.label, body_.Get(), { textL, top, textR, top + 20 }, t_.text);
        DrawText(c.desc, caption_.Get(), { textL, top + 20, textR, top + 20 + descH + 2 }, t_.text2, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    }
    const wchar_t end[2] = { c.action == kCopyReport ? (wchar_t)0xE8C8 : (wchar_t)0xE8A7, 0 };   // copy, or open in new window
    DrawText(end, icon_.Get(), { r.right - kPad - 16, r.top, r.right - kPad, r.bottom }, t_.text2, DWRITE_TEXT_ALIGNMENT_CENTER);
    if (focused) FocusRing(r, 6);
}

void Window::DrawCtl(int i, bool inContent) {
    const Ctl& c = ctls[i];
    if (!c.visible) return;
    const D2D1_RECT_F r = ViewRect(i);
    const bool hot = hot_ == i && c.enabled, focused = focus_ == i && kbdCues_ && HasFocus();
    const float lit = c.enabled ? Hover(i) : 0.f;   // hot, fading in and out
    const D2D1_COLOR_F tc = c.enabled ? t_.text : t_.disabled;
    const float cy = (r.top + r.bottom) / 2;
    (void)inContent;
    switch (c.kind) {
    case Kind::NavItem: {
        const bool sel = c.owner == page_;
        // High contrast: the selected page in the highlight colours, a plain outline on hover.
        if (sel || lit > 0) FillRound(r, 4, Faded(t_.selFill, sel ? 1.f : lit));
        if (t_.contrast && hot && !sel) StrokeRound(r, 4, t_.text);
        const D2D1_COLOR_F nc = t_.contrast && sel ? t_.onAccent : t_.text;
        wchar_t ic[2] = { pages_[c.owner].icon, 0 };
        D2D1_COLOR_F gc = nc;   // each page's glyph in its own colour; Debug in the caution colour
        if (!t_.contrast && pages_[c.owner].tint != 1) {
            const unsigned tint = pages_[c.owner].tint;
            gc = tint ? Rgb((tint >> 16) & 255, (tint >> 8) & 255, tint & 255) : t_.dark ? Rgb(252, 225, 0) : Rgb(157, 93, 0);
        }
        DrawText(ic, icon_.Get(), { r.left + 14, r.top, r.left + 34, r.bottom }, gc);
        const int mark = NewMark(i);
        const float markW = NewMarkWidth(mark);
        DrawText(c.label, body_.Get(), { r.left + 46, r.top, r.right - 8 - markW, r.bottom }, nc);
        DrawNewMark(mark, r.right - 12 - markW + 10, cy, sel);
        if (focused) FocusRing(r, 4);
        break;
    }
    case Kind::Combo: case Kind::EditCombo: case Kind::Edit: {
        const bool editing = editing_ == i;
        const D2D1_COLOR_F fill = editing ? (t_.dark ? Rgb(31, 31, 31) : Rgb(255, 255, 255)) : Mix(t_.ctlFill, t_.ctlHover, lit);
        FillRound(r, 4, t_.contrast ? t_.bg : fill);
        StrokeRound(r, 4, c.enabled ? t_.ctlStroke : t_.cardStroke);
        if (t_.contrast) StrokeRound(r, 4, tc);
        if (c.kind != Kind::Combo && c.enabled) {   // text boxes: a bottom line, accent and thicker while editing
            const float th = (editing ? std::round(2 * scale_) : 1) / scale_;
            brush_->SetColor(editing ? t_.accent : t_.ctlStrokeBottom);
            rt_->PushAxisAlignedClip({ Snap(r.left), Snap(r.bottom) - th, Snap(r.right), Snap(r.bottom) }, D2D1_ANTIALIAS_MODE_ALIASED);
            rt_->FillRoundedRectangle(D2D1::RoundedRect({ Snap(r.left), Snap(r.top), Snap(r.right), Snap(r.bottom) }, 4, 4), brush_.Get());
            rt_->PopAxisAlignedClip();
        }
        const float textR = r.right - (c.kind == Kind::Edit ? 10 : 34);
        if (!editing) {
            std::wstring v = ValueText(i);
            if (c.kind == Kind::Edit && c.key == L"WeatherCity" && v.empty()) {
                DrawText(L"Not set", body_.Get(), { r.left + 11, r.top, textR, r.bottom }, t_.disabled);
            } else {
                DrawText(v, body_.Get(), { r.left + 11, r.top, textR, r.bottom }, tc);
            }
        }
        if (c.kind != Kind::Edit) {
            const wchar_t chev[2] = { 0xE70D, 0 };
            DrawText(chev, iconSmall_.Get(), { r.right - 30, r.top, r.right - 10, r.bottom }, c.enabled ? t_.text2 : t_.disabled,
                     DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (focused && !editing) FocusRing(r, 4);
        break;
    }
    case Kind::Toggle: {
        const bool on = ToggleOn(i);
        const D2D1_RECT_F sw{ r.right - 40, cy - 10, r.right, cy + 10 };
        DrawText(on ? L"On" : L"Off", bodyRight_.Get(), { sw.left - 48, r.top - 4, sw.left - 12, r.bottom + 4 }, tc,
                 DWRITE_TEXT_ALIGNMENT_TRAILING);
        const auto kn = knobs_.find(c.id);
        const float p = kn != knobs_.end() && Moving(kn->second.slide) ? At(kn->second.slide) : on ? 1.f : 0.f;   // 0 off .. 1 on
        const float held = kn != knobs_.end() ? At(kn->second.press) : 0.f;
        if (p < 1) {   // the outline of off, fading out under the fill of on
            if (lit > 0) FillRound(sw, 10, Faded(t_.dark ? Rgb(255, 255, 255, 0.06f) : Rgb(0, 0, 0, 0.04f), lit * (1 - p)));
            StrokeRound(sw, 10, Faded(c.enabled ? t_.toggleOff : t_.disabled, 1 - p));
        }
        if (p > 0) {
            FillRound(sw, 10, Faded(c.enabled ? t_.accent : t_.disabled, p));
            if (lit > 0 && !t_.contrast) FillRound(sw, 10, Faded(t_.dark ? Rgb(255, 255, 255, 0.08f) : Rgb(0, 0, 0, 0.08f), lit * p));
        }
        // The knob: wider while held down, and squashed (longer, flatter) on its way across.
        const float squash = 4 * p * (1 - p);
        const float k = 5 + lit + p, rx = k + 3 * held + 4 * squash, ry = k - 1.5f * squash;
        const float kx = sw.left + 10 + p * (sw.right - sw.left - 20) + 3 * held * (1 - 2 * p);   // (held: it widens inwards)
        const D2D1_COLOR_F kc = Mix(c.enabled ? t_.toggleOff : t_.disabled, t_.onAccent, p);
        brush_->SetColor(kc);
        if (rx == ry) rt_->FillEllipse(D2D1::Ellipse({ kx, cy }, k, k), brush_.Get());
        else rt_->FillRoundedRectangle(D2D1::RoundedRect({ kx - rx, cy - ry, kx + rx, cy + ry }, ry, ry), brush_.Get());
        if (focused) FocusRing(sw, 10);
        break;
    }
    case Kind::Slider: {
        const double v = std::clamp(SliderValue(i), c.lo, c.hi);   // past an end: the thumb waits there
        const float f = (float)((v - c.lo) / (c.hi - c.lo));
        const float x = r.left + 10 + f * (r.right - r.left - 20);
        DrawText(ValueText(i), bodyRight_.Get(), { r.left - 90, r.top - 6, r.left - 10, r.bottom + 6 }, tc, DWRITE_TEXT_ALIGNMENT_TRAILING);
        FillRound({ r.left + 10, cy - 2, r.right - 10, cy + 2 }, 2, c.enabled ? t_.track : t_.disabled);
        FillRound({ r.left + 10, cy - 2, x, cy + 2 }, 2, c.enabled ? t_.accent : t_.disabled);
        brush_->SetColor(t_.contrast ? t_.bg : t_.dark ? Rgb(69, 69, 69) : Rgb(255, 255, 255));
        rt_->FillEllipse(D2D1::Ellipse({ x, cy }, 10, 10), brush_.Get());
        brush_->SetColor(t_.contrast ? t_.text : t_.ctlStroke);
        rt_->DrawEllipse(D2D1::Ellipse({ x, cy }, 9.5f, 9.5f), brush_.Get(), 1 / scale_);
        brush_->SetColor(c.enabled ? t_.accent : t_.disabled);
        const float k = drag_ == i ? 5.f : 6 + lit;
        rt_->FillEllipse(D2D1::Ellipse({ x, cy }, k, k), brush_.Get());
        if (focused) FocusRing({ r.left, r.top - 2, r.right, r.bottom + 2 }, 6);
        break;
    }
    case Kind::Color: {
        FillRound(r, 4, FromRef(ParseColor(c.value, RGB(255, 255, 255))));
        StrokeRound(r, 4, t_.contrast ? t_.text2 : Mix(t_.dark ? Rgb(120, 120, 120) : Rgb(160, 160, 160), t_.text2, lit));
        if (focused) FocusRing(r, 4);
        break;
    }
    case Kind::Button: {
        const bool undo = c.action == kUndo;
        if (c.action == kGetUpdate) {   // the one thing to do on the page: an accent button
            // Readable text on the green: black on the bright dark-theme green, white on the deeper link green.
            D2D1_COLOR_F fill = t_.contrast ? t_.accent : t_.dark ? t_.accent : t_.link;
            if (!t_.contrast) fill.a = 1 - 0.1f * lit;
            const D2D1_COLOR_F text = t_.contrast ? t_.onAccent : t_.dark ? Rgb(0, 0, 0) : Rgb(255, 255, 255);
            FillRound(r, 4, fill);
            if (t_.contrast) StrokeRound(r, 4, t_.onAccent);
            DrawText(c.label, body_.Get(), r, text, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (focused) FocusRing(r, 4);
            break;
        }
        if (c.action == kCheckUpdates && (busyOn_ || Moving(busy_))) { DrawBusyButton(c, r, lit, focused); break; }
        FillRound(r, 4, t_.contrast ? t_.bg : Mix(t_.ctlFill, t_.ctlHover, lit));
        StrokeRound(r, 4, t_.contrast ? tc : t_.ctlStroke);
        if (undo) {
            const wchar_t ic[2] = { 0xE7A7, 0 };
            DrawText(ic, iconSmall_.Get(), { r.left + 12, r.top, r.left + 28, r.bottom }, tc);
            DrawText(c.label, body_.Get(), { r.left + 36, r.top, r.right - 8, r.bottom }, tc);
        } else {
            DrawText(c.label, body_.Get(), r, tc, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (focused) FocusRing(r, 4);
        break;
    }
    case Kind::Reset: {   // "Reset" / "Use for all": a small button in the card's bottom strip
        FillRound(r, 4, t_.contrast ? t_.bg : pressed_ == i && hot ? t_.cardPress : Mix(t_.ctlFill, t_.ctlHover, lit));
        StrokeRound(r, 4, t_.contrast ? tc : t_.ctlStroke);
        DrawText(c.label, body_.Get(), r, tc, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (focused) FocusRing(r, 4);
        break;
    }
    case Kind::Link: {
        if (c.look == LinkLook::Card) { DrawLinkCard(i); break; }
        if (c.look == LinkLook::Crumb) {   // the parent's name in a sub-page's title: grey, the link colour under the mouse
            DrawText(c.label, title_.Get(), r, Mix(t_.text2, t_.link, lit));
            if (focused) FocusRing(r, 4);
            break;
        }
        if (c.look == LinkLook::Title) {
            DrawText(c.label, body_.Get(), { r.left + 2, r.top, r.right, r.bottom }, Mix(t_.link, t_.text, lit));
            if (focused) FocusRing(r, 4);
            break;
        }
        D2D1_COLOR_F col = c.enabled ? t_.link : t_.disabled;
        if (c.look == LinkLook::Footer) {   // "Every setting explained": a help glyph and a link
            if (!t_.contrast) col.a = 1 - 0.2f * lit;
            const wchar_t g[2] = { c.icon, 0 };
            DrawText(g, icon_.Get(), { r.left, r.top, r.left + 18, r.bottom }, t_.text2, DWRITE_TEXT_ALIGNMENT_CENTER);
            DrawText(c.label, body_.Get(), { r.left + 28, r.top, r.right, r.bottom }, col);
            if (lit > 0) {
                brush_->SetColor(Faded(col, lit));
                const float uy = Snap(cy + 9) + 0.5f / scale_;
                rt_->DrawLine({ r.left + 28, uy }, { r.left + 28 + TextWidth(c.label, body_.Get()), uy }, brush_.Get(), 1 / scale_);
            }
            if (focused) FocusRing(r, 4);
            break;
        }
        if (!t_.contrast) col.a = 1 - 0.2f * lit;
        if (c.kind == Kind::Link) {
            const bool copy = c.action == kCopyReport || c.action == kCopyDigest;
            const wchar_t ic[2] = { copy ? (wchar_t)0xE8C8 : (wchar_t)0xE8A7, 0 };   // Copy / Open in new window
            DrawText(c.label, body_.Get(), { r.left + 2, r.top, r.right - 24, r.bottom }, col);
            DrawText(ic, iconSmall_.Get(), { r.right - 20, r.top, r.right - 4, r.bottom }, col);
        } else {
            DrawText(c.label, body_.Get(), r, col, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (lit > 0) {
            brush_->SetColor(Faded(col, lit));
            const float uy = Snap(cy + 9) + 0.5f / scale_;
            const float l = c.kind == Kind::Link ? r.left + 2 : r.left + 8;
            const float rr = c.kind == Kind::Link ? r.left + 2 + TextWidth(c.label, body_.Get()) : r.right - 8;
            rt_->DrawLine({ l, uy }, { rr, uy }, brush_.Get(), 1 / scale_);
        }
        if (focused) FocusRing(r, 4);
        break;
    }
    case Kind::Chevron: {   // an expander's open/close button, or the way into a sub-page
        const bool open = c.subPage < 0 && IsExpanded(c.exp);
        if (lit > 0) FillRound(r, 4, Faded(t_.selFill, lit));
        if (t_.contrast && hot) StrokeRound(r, 4, t_.text);
        const wchar_t g[2] = { c.subPage >= 0 ? (wchar_t)0xE76C : open ? (wchar_t)0xE70E : (wchar_t)0xE70D, 0 };
        DrawText(g, iconSmall_.Get(), r, c.enabled ? t_.text2 : t_.disabled, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (focused) FocusRing(r, 4);
        break;
    }
    case Kind::Static: {   // a strip under the content
        // Windows' caution colours (SystemFillColorCaution and its background); high contrast: outlined.
        const D2D1_COLOR_F fg = t_.contrast ? t_.text : t_.dark ? Rgb(252, 225, 0) : Rgb(157, 93, 0);
        const D2D1_COLOR_F bg = t_.contrast ? t_.bg : t_.dark ? Rgb(67, 53, 25) : Rgb(255, 244, 206);
        const float ly = Snap(c.action == kFileNote ? r.top : h_ - kFooterH) + 0.5f / scale_;
        if (c.action == kFileNote) {   // Overlook.ini can't be read or saved: a warning glyph and the reason
            brush_->SetColor(bg);
            rt_->FillRectangle({ r.left, Snap(r.top), r.right, r.bottom }, brush_.Get());
            brush_->SetColor(fg);
            rt_->DrawLine({ r.left, ly }, { r.right, ly }, brush_.Get(), 1 / scale_);
            const wchar_t warn[2] = { 0xE7BA, 0 };
            DrawText(warn, iconSmall_.Get(), { r.left + 16, r.top + 10, r.left + 32, r.top + 26 }, fg);
            DrawText(c.label, caption_.Get(), { r.left + kCautionText, r.top + 10, r.right - 24, r.bottom - 10 }, t_.text,
                     DWRITE_TEXT_ALIGNMENT_LEADING, false);
            break;
        }
        // DEBUG MODE: a caution-coloured badge and how to leave
        brush_->SetColor(t_.cardStroke);
        rt_->DrawLine({ kPaneW, ly }, { w_, ly }, brush_.Get(), 1 / scale_);
        const float rad = (r.bottom - r.top) / 2;
        FillRound(r, rad, bg);
        StrokeRound(r, rad, fg);
        const wchar_t bug[2] = { 0xEBE8, 0 };
        DrawText(bug, iconSmall_.Get(), { r.left + 10, r.top, r.left + 24, r.bottom }, fg);
        DrawText(L"DEBUG MODE", badge_.Get(), { r.left + 28, r.top, r.right - 8, r.bottom }, fg);
        DrawText(c.desc, caption_.Get(), { r.right + 12, r.top, w_ - 24, r.bottom }, t_.text2);
        break;
    }
    }
}

// "Check for updates" while the check runs, and on its way there and back: the button narrows to a circle at its
// right end, its label gives way to a turning ring. With animations off: the button, saying "Checking...".
void Window::DrawBusyButton(const Ctl& c, const D2D1_RECT_F& r, float hover, bool focused) {
    const float b = At(busy_), size = r.bottom - r.top;
    const D2D1_RECT_F s{ r.left + (r.right - size - r.left) * b, r.top, r.right, r.bottom };
    const float rad = 4 + (size / 2 - 4) * b;
    FillRound(s, rad, t_.contrast ? t_.bg : Mix(t_.ctlFill, t_.ctlHover, hover * (1 - b)));
    StrokeRound(s, rad, t_.contrast ? t_.text : t_.ctlStroke);
    const float cx = (s.left + s.right) / 2, cy = (s.top + s.bottom) / 2, half = (r.right - r.left) / 2;
    if (!busySpins_) DrawText(L"Checking\u2026", body_.Get(), r, t_.text, DWRITE_TEXT_ALIGNMENT_CENTER);
    else if (b < 0.5f) DrawText(c.label, body_.Get(), { cx - half, r.top, cx + half, r.bottom }, Faded(t_.text, 1 - 2 * b), DWRITE_TEXT_ALIGNMENT_CENTER);
    if (busySpins_ && b > 0.5f && d2d_) {   // an arc that turns, and grows and shrinks as it does, like Windows' own
        const float kPi = 3.14159265f, t = (float)(motion_ - busySince_), R = 8;
        const float from = std::fmod(t * 1.1f, 1.f) * 2 * kPi, sweep = kPi * (0.4f + 0.45f * (1 - std::cos(t * 4)));   // 0.4 to 1.3 half turns
        const auto at = [&](float a) { return D2D1::Point2F(cx + R * std::sin(a), cy - R * std::cos(a)); };
        ComPtr<ID2D1PathGeometry> arc;
        ComPtr<ID2D1GeometrySink> sink;
        ComPtr<ID2D1StrokeStyle> round;
        d2d_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, &round);
        if (SUCCEEDED(d2d_->CreatePathGeometry(&arc)) && SUCCEEDED(arc->Open(&sink))) {
            sink->BeginFigure(at(from), D2D1_FIGURE_BEGIN_HOLLOW);
            sink->AddArc(D2D1::ArcSegment(at(from + sweep), D2D1::SizeF(R, R), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                          sweep > kPi ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            brush_->SetColor(Faded(t_.contrast ? t_.text : t_.accent, 2 * b - 1));
            rt_->DrawGeometry(arc.Get(), brush_.Get(), 2.5f, round.Get());
        }
    }
    if (focused) FocusRing(s, rad);
}

void Window::DrawPopup() {
    if (popup_.ctl < 0) return;
    const Ctl& c = ctls[popup_.ctl];
    const D2D1_RECT_F r = popup_.rc;
    // Opening: the list grows out of its control and fades in, its items already in place inside it.
    D2D1_RECT_F v = r;   // the part shown
    const bool grows = Moving(popupOpen_);
    const D2D1_TEXT_ANTIALIAS_MODE textMode = rt_->GetTextAntialiasMode();
    if (grows) {
        const float p = Progress(popupOpen_), e = EaseIn(p);
        v.top = popup_.y0 + (r.top - popup_.y0) * e;
        v.bottom = popup_.y1 + (r.bottom - popup_.y1) * e;
        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);   // (ClearType needs an opaque background)
        rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             D2D1::IdentityMatrix(), std::min(1.f, p / 0.5f)), nullptr);
    }
    // A soft shadow under the list.
    for (int k = 1; k <= 4; ++k)
        FillRound(Inflate({ v.left, v.top + 2, v.right, v.bottom + 2 }, (float)k * 1.5f, (float)k * 1.5f), 8 + k * 1.5f,
                  Rgb(0, 0, 0, t_.dark ? 0.09f : 0.035f));
    FillRound(v, 8, t_.popup);
    StrokeRound(v, 8, t_.contrast ? t_.text : t_.dark ? Rgb(20, 20, 20) : Rgb(220, 220, 220));
    if (grows) rt_->PushAxisAlignedClip(Inflate(v, -1, -1), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const int n = (int)c.options.size();
    if (popup_.shown < n) {   // a scrolling list: a thin thumb on the right
        const float trackH = r.bottom - r.top - 8;
        const float th = std::max(16.f, trackH * popup_.shown / n);
        const float tt = r.top + 4 + (trackH - th) * popup_.first / std::max(1, n - popup_.shown);
        FillRound({ r.right - 6, tt, r.right - 3, tt + th }, 1.5f, t_.text2);
    }
    for (int o = popup_.first; o < std::min(n, popup_.first + popup_.shown); ++o) {
        const int k = o - popup_.first;
        const D2D1_RECT_F it{ r.left + 4, r.top + 4 + k * popup_.itemH, r.right - (popup_.shown < n ? 8.f : 4.f),
                              r.top + 4 + (k + 1) * popup_.itemH };
        const bool sel = (int)o == popup_.sel, hot = (int)o == popup_.hot;
        // High contrast: hot and selected items in the highlight colours (selFill is the highlight there too).
        const bool lit = (hot || sel) && t_.contrast;
        if (hot || sel) FillRound(Inflate(it, 0, -1), 4, lit ? t_.accent : t_.selFill);
        if (sel) FillRound({ it.left, (it.top + it.bottom) / 2 - 8, it.left + 3, (it.top + it.bottom) / 2 + 8 }, 1.5f,
                           lit ? t_.onAccent : t_.accent);
        const D2D1_COLOR_F tc = lit ? t_.onAccent : t_.text;
        const std::wstring& label = c.options[o].label.empty() ? c.options[o].value : c.options[o].label;
        if (c.kind == Kind::EditCombo) {
            DrawText(c.options[o].value, caption_.Get(), { it.left + 12, it.top, it.right - 12, it.bottom }, lit ? tc : t_.text2,
                     DWRITE_TEXT_ALIGNMENT_TRAILING);
            DrawText(label, body_.Get(), { it.left + 12, it.top, it.right - 120, it.bottom }, tc);
        } else {
            DrawText(label, body_.Get(), { it.left + 12, it.top, it.right - 12, it.bottom }, tc);
        }
    }
    if (grows) {
        rt_->PopAxisAlignedClip();
        rt_->PopLayer();
        rt_->SetTextAntialiasMode(textMode);
    }
}

// ================================================================== input

int Window::HitTest(float x, float y) const {
    if (popup_.ctl >= 0) return -1;
    const D2D1_RECT_F cr = ContentRect();
    int card = -1, subCard = -1;
    for (size_t i = 0; i < ctls.size(); ++i) {
        const Ctl& c = ctls[i];
        if (!c.visible || c.collapsed || c.page == -2 || (c.page >= 0 && c.page != ActivePage()) || c.kind == Kind::Static) continue;
        if (c.page >= 0 && !Inside(cr, x, y)) continue;
        D2D1_RECT_F r = ViewRect((int)i);
        if (c.kind == Kind::Slider) r = Inflate(r, 4, 6);
        if (c.kind == Kind::Toggle) r = { r.left - 48, r.top - 6, r.right, r.bottom + 6 };
        if (Inside(r, x, y)) return (int)i;
        const bool opensSub = c.kind == Kind::Chevron && c.subPage >= 0;
        if ((c.kind == Kind::Toggle || (c.kind == Kind::Chevron && c.cardHit) || opensSub) && c.page >= 0) {
            D2D1_RECT_F k = c.card;
            const float dy = cr.top - scroll_;
            k.top += dy; k.bottom += dy;
            if (Inside(k, x, y)) (opensSub ? subCard : card) = (int)i;
        }
    }
    // A card that opens a sub-page opens it from anywhere on it, as in Windows' own Settings; its switch
    // toggles only from the switch itself.
    return subCard >= 0 ? subCard : card;
}

// The chevron that opens a sub-page from the same card as `lc`, or -1.
int Window::SubChevron(int lc) const {
    const D2D1_RECT_F& k = ctls[lc].card;
    for (size_t i = 0; i < ctls.size(); ++i) {
        const Ctl& c = ctls[i];
        if (c.kind == Kind::Chevron && c.subPage >= 0 && c.page == ctls[lc].page && c.card.left == k.left &&
            c.card.top == k.top && c.card.right == k.right && c.card.bottom == k.bottom) return (int)i;
    }
    return -1;
}

void Window::SetFocusCtl(int i, bool keyboard) {
    if (i < 0 || i >= (int)ctls.size()) return;
    if (editing_ >= 0 && editing_ != i) EndEdit(true);
    if (GetFocus() != hwnd && editing_ < 0) SetFocus(hwnd);
    focus_ = i;
    EnsureVisible(i);
    if (keyboard && (ctls[i].kind == Kind::Edit || ctls[i].kind == Kind::EditCombo) && ctls[i].enabled) StartEdit(i);
    else NotifyFocus();
    Invalidate();
}

void Window::MoveFocus(int dir) {
    const auto order = FocusOrder();
    if (order.empty()) return;
    auto at = std::find(order.begin(), order.end(), focus_);
    int pos = at == order.end() ? (dir > 0 ? -1 : 0) : (int)(at - order.begin());
    pos = (pos + dir + (int)order.size()) % (int)order.size();
    SetFocusCtl(order[pos], true);
}

// With a backslash at its end, the path can only be the folder.
static void OpenDataFolder(HWND hwnd) {
    ShellExecuteW(hwnd, L"open", (DataDir() + L"\\").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void Window::Activate(int i) {
    Ctl& c = ctls[i];
    if (!c.enabled || !c.visible) return;
    switch (c.kind) {
    case Kind::NavItem: SetPage(c.owner); break;
    case Kind::Toggle: {
        const bool on = !ToggleOn(i);
        if (!c.monitorId.empty()) WriteShowMonitor(i, on);
        else { Write(i, on ? L"1" : L"0"); UiaRaiseToggle(*this, i, on); }
        break;
    }
    case Kind::Combo: if (popup_.ctl == i) ClosePopup(false); else OpenPopup(i); break;
    case Kind::Edit: case Kind::EditCombo: StartEdit(i); break;
    case Kind::Color: PickColor(i); break;
    case Kind::Reset: ResetOverride(i); break;
    case Kind::Chevron:
        if (c.subPage >= 0) OpenSub(c.subPage, i);
        else SetExpanded(c.exp, !IsExpanded(c.exp));
        break;
    case Kind::Button: case Kind::Link:
        if (c.action == kBack) CloseSub(true);
        else if (c.action == kAllSeen) AllSeen();
        else if (c.action == kUndo) Undo();
        else if (c.action == kOpenIni) ShellExecuteW(hwnd, L"open", iniPath_.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else if (c.action == kUrl) ShellExecuteW(hwnd, L"open", c.url.c_str(), c.args.empty() ? nullptr : c.args.c_str(), nullptr, SW_SHOWNORMAL);
        else if (c.action == kOpenFolder) OpenDataFolder(hwnd);
        else if (c.action == kOpenLog) {   // Explorer with Overlook.log selected, or just the folder
            const std::wstring log = ExeBase() + L".log";
            bool shown = false;
            if (GetFileAttributesW(log.c_str()) != INVALID_FILE_ATTRIBUTES)
                if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(log.c_str())) {
                    shown = SUCCEEDED(SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0));
                    ILFree(pidl);
                }
            if (!shown) OpenDataFolder(hwnd);
        }
        else if (c.action == kCopyReport || c.action == kCopyDigest) CopyReport(i);
        else if (c.action == kUseSaver) UseAsScreensaver(i);
        else if (c.action == kPlayOne || c.action == kPlayAll) { if (host_.playDigits) host_.playDigits(c.action == kPlayAll); }
        else if (c.action == kRestore) SetExpanded(c.exp, !IsExpanded(c.exp));
        else if (c.action == kNewProfile) AddProfile();
        else if (c.action == kDeleteProfile) DeleteProfile();
        else if (c.action == kRestoreNo) CloseRestore();
        else if (c.action == kRestoreYes) RestoreDefaults();
        else if (c.action == kCheckUpdates) { if (host_.checkUpdates) host_.checkUpdates(); LoadValues(); }
        else if (c.action == kGetUpdate)
            ShellExecuteW(hwnd, L"open", UpdateDownloadUrl(UpdateCurrent()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else if (c.action == kWhatsNew)
            ShellExecuteW(hwnd, L"open", UpdatePageUrl(UpdateCurrent()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else if (c.action == kAppsDefault)
            for (size_t j = 0; j < ctls.size(); ++j) if (ctls[j].key == L"NowPlayingApps") Write((int)j, ctls[j].defValue);
        break;
    case Kind::Slider: case Kind::Static: break;
    }
}

// ================================================================== debug menu

// Ctrl+Shift+D: DebugMode on or off, written like any other key so the clock reloads (and logs it).
void Window::ToggleDebug() {
    EndEdit(true);
    ClosePopup(false);
    if (sliderPending_) CommitSlider();
    const bool on = !debug_;
    IniDoc d;
    ReadIni(d);
    BackupIniOnce(iniPath_);
    d.Set(L"Clock", L"DebugMode", on ? L"1" : L"0");
    if (!d.Save(iniPath_)) { NotSaved(); return; }
    Saved();
    LoadValues();
    if (debug_) SetPage(kDebugPage);
    for (size_t j = 0; j < ctls.size(); ++j)
        if (ctls[j].key == L"DebugMode") UiaRaiseToggle(*this, (int)j, debug_);
}

// "Use as screensaver...": Overlook.scr is brought up to date in the settings folder (see SyncSaverCopy), then
// Windows' own install verb opens Screen Saver Settings with it selected. Nothing is written to the
// registry here; the choice is made in that dialog. A failed copy shows its reason under the button.
void Window::UseAsScreensaver(int i) {
    DWORD err = 0;
    if (SyncSaverCopy(true, &err) == SaverSync::Failed) {
        wchar_t msg[256] = L"";
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, err, 0, msg, ARRAYSIZE(msg), nullptr);
        std::wstring why = Trim(msg);
        if (why.empty()) why = L"error " + std::to_wstring(err);
        saverError_ = L"Couldn’t copy Overlook.exe to Overlook.scr: " + why;
        LoadValues();
        UiaRaiseNotice(*this, i, saverError_, L"OverlookScreensaver");
        return;
    }
    if (!saverError_.empty()) { saverError_.clear(); LoadValues(); }
    // Windows' own Install verb for .scr files (the right-click Install), so the path is passed as it expects.
    ShellExecuteW(hwnd, L"install", SaverPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// "Copy report": the effects report as plain text on the clipboard, or the offered zip's SHA-256
// (the General page's Copy); the link says "Copied" until the page changes.
void Window::CopyReport(int i) {
    std::wstring text = ctls[i].action == kCopyDigest ? UpdateCurrent().latest.zipSha256 : EffectsReport();
    if (text.empty()) { MessageBeep(MB_ICONWARNING); return; }
    bool ok = false;
    if (OpenClipboard(hwnd)) {
        EmptyClipboard();
        if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t))) {
            if (void* p = GlobalLock(mem)) {
                memcpy(p, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
                GlobalUnlock(mem);
                ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
            }
            if (!ok) GlobalFree(mem);
        }
        CloseClipboard();
    }
    if (!ok) { MessageBeep(MB_ICONWARNING); return; }
    const std::wstring was = ctls[i].label;
    ctls[i].label = L"Copied";
    Layout();
    Invalidate();
    UiaRaiseName(*this, i, was);
    UiaRaiseNotice(*this, i, L"Copied to the clipboard", L"OverlookCopy");
}

// A value from the file past the track's end can be stepped back from, but never pushed further out.
void Window::SetSlider(int i, double v, bool commitNow) {
    Ctl& c = ctls[i];
    Used(c.key);
    const double lo = SliderMin(i), hi = SliderMax(i);
    v = std::clamp(v, lo, hi);
    v = c.lo + std::round((v - c.lo) / c.step) * c.step;
    v = std::clamp(v, lo, hi);
    const std::wstring s = Fmt(v, c.decimals);
    if (sliderPending_ && sliderCtl_ != i) CommitSlider();
    if (s != c.value) {
        c.value = s;
        sliderCtl_ = i;
        sliderPending_ = true;
        NotifyValue(i);
        UpdateEnabled();
        Invalidate();
    }
    if (commitNow) CommitSlider();
    else if (sliderPending_) SetTimer(hwnd, TIMER_SLIDER, 150, nullptr);
}

void Window::CommitSlider() {
    KillTimer(hwnd, TIMER_SLIDER);
    if (!sliderPending_) return;
    sliderPending_ = false;
    const int i = sliderCtl_;
    const std::wstring v = ctls[i].value;
    ctls[i].value = Effective(ctls[i], nullptr);   // so Write sees the change
    Write(i, v);
}

void Window::StepSlider(int i, double steps, bool big) {
    const Ctl& c = ctls[i];
    SetSlider(i, SliderValue(i) + steps * (big ? c.big : c.step), false);
}

void Window::SliderFromX(int i, float x) {
    const D2D1_RECT_F r = ViewRect(i);
    const Ctl& c = ctls[i];
    const double f = std::clamp((x - (r.left + 10)) / (r.right - r.left - 20), 0.f, 1.f);
    SetSlider(i, c.lo + f * (c.hi - c.lo), false);
}

void Window::ComboStep(int i, int dir) {
    const Ctl& c = ctls[i];
    int cur = -1;
    for (size_t o = 0; o < c.options.size(); ++o) if (_wcsicmp(c.options[o].value.c_str(), c.value.c_str()) == 0) cur = (int)o;
    const int next = std::clamp(cur + dir, 0, (int)c.options.size() - 1);
    if (next != cur) SelectOption(i, next);
}

void Window::SelectOption(int i, int opt) {
    Ctl& c = ctls[i];
    if (opt < 0 || opt >= (int)c.options.size()) return;
    Used(KeyOf(c));
    if (c.action == kScope) { SetScope(opt); return; }
    if (c.action == kProfile) { UseProfile(std::wstring(c.options[opt].value)); return; }   // (a copy: the list is made anew)
    if (editing_ == i) {
        SetWindowTextW(edit_, c.options[opt].value.c_str());
        EndEdit(true);
        return;
    }
    Write(i, c.options[opt].value);
}

void Window::OpenPopup(int i) {
    if (ctls[i].action == kProfile && ReadProfiles()) LoadValues();   // (nothing watches the folder; before c: it can add rows to ctls)
    Ctl& c = ctls[i];
    if (c.options.empty()) return;
    Used(KeyOf(c));   // (a look at the choices is enough)
    if (editing_ >= 0 && editing_ != i) EndEdit(true);
    EnsureVisible(i);
    popup_.ctl = i;
    popup_.sel = -1;
    for (size_t o = 0; o < c.options.size(); ++o) if (_wcsicmp(c.options[o].value.c_str(), c.value.c_str()) == 0) popup_.sel = (int)o;
    popup_.hot = popup_.sel >= 0 ? popup_.sel : 0;
    popup_.itemH = 36;
    const D2D1_RECT_F b = ViewRect(i);
    float wdt = b.right - b.left;
    for (auto& o : c.options) {
        float need = TextWidth(o.label.empty() ? o.value : o.label, body_.Get()) + 40;
        if (c.kind == Kind::EditCombo) need += TextWidth(o.value, caption_.Get()) + 24;
        wdt = std::max(wdt, need);
    }
    const int n = (int)c.options.size();
    popup_.first = 0;
    popup_.shown = n;
    float hgt = n * popup_.itemH + 8;
    D2D1_RECT_F r{ b.right - wdt, b.bottom + 4, b.right, b.bottom + 4 + hgt };
    if (r.left < 8) { r.right += 8 - r.left; r.left = 8; }
    if (hgt > h_ - 16) {   // taller than the window (Simulate weather): a scrolling list around the control
        popup_.shown = std::max(1, (int)((h_ - 16 - 8) / popup_.itemH));
        hgt = popup_.shown * popup_.itemH + 8;
        r.top = std::clamp((b.top + b.bottom) / 2 - hgt / 2, 8.f, std::max(8.f, h_ - 8 - hgt));
        r.bottom = r.top + hgt;
        popup_.first = std::clamp(popup_.hot - popup_.shown / 2, 0, n - popup_.shown);
    } else {
        if (r.bottom > h_ - 8) { r.bottom = b.top - 4; r.top = r.bottom - hgt; }
        if (r.top < 8) { r.top = 8; r.bottom = r.top + hgt; }
    }
    popup_.rc = r;
    // It grows from one row's height at the edge beside the control (or over it, for a list as tall as the window).
    popup_.y0 = r.top >= b.bottom ? r.top : r.bottom <= b.top ? r.bottom - popup_.itemH
              : std::clamp(b.top, r.top, std::max(r.top, r.bottom - popup_.itemH));
    popup_.y1 = popup_.y0 + popup_.itemH;
    StartGlide(popupOpen_, 0, 1, kControlSec);
    hot_ = -1;
    Invalidate();
    NotifyValue(i);
    if (hwnd) PostMessageW(hwnd, WM_APP_POPUP, (WPARAM)i, 0);   // the list's items and the focus on one, after a UI Automation Expand returns
}

void Window::ClosePopup(bool accept) {
    if (popup_.ctl < 0) return;
    const int i = popup_.ctl, opt = popup_.hot;
    // Closing on the item already chosen changes nothing: for a monitor it would otherwise
    // pin [Clock]'s value in its section, and later [Clock] changes would stop reaching it.
    const bool pick = accept && opt != popup_.sel;
    if (pick) UiaRaiseItemSelected(*this, i, opt);   // (while the item still exists)
    popup_.ctl = -1;
    popupOpen_ = Glide();
    Invalidate();
    if (pick) SelectOption(i, opt);
    NotifyValue(i);
    UiaRaiseStructure(*this, UiaNode::Ctl, i);
    if (focus_ == i && editing_ < 0 && hwnd && GetFocus() == hwnd) UiaRaiseFocus(*this, i);
}

void Window::StartEdit(int i, bool selectAll) {
    Ctl& c = ctls[i];
    if (editing_ == i) return;
    if (editing_ >= 0) EndEdit(true);
    EnsureVisible(i);
    editing_ = i;
    focus_ = i;
    editLive_ = c.value;
    const D2D1_RECT_F r = ViewRect(i);
    const float right = r.right - (c.kind == Kind::EditCombo ? 34 : 8);
    TEXTMETRICW tm{};
    HDC dc = GetDC(edit_);
    HGDIOBJ old = SelectObject(dc, editFont_);
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(edit_, dc);
    const int hpx = tm.tmHeight + 2;
    const int x = (int)std::lround((r.left + 10) * scale_), y = (int)std::lround((r.top + r.bottom) / 2 * scale_) - hpx / 2;
    SetWindowTextW(edit_, c.value.c_str());
    SetWindowPos(edit_, HWND_TOP, x, y, (int)std::lround(right * scale_) - x, hpx, SWP_SHOWWINDOW);
    SendMessageW(edit_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(1, 1));
    // Narrator: the edit box is named after its setting.
    ComPtr<IAccPropServices> props;
    if (SUCCEEDED(CoCreateInstance(CLSID_AccPropServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&props)))) {
        const std::wstring name = UiaName(i);
        props->SetHwndPropStr(edit_, (DWORD)OBJID_CLIENT, CHILDID_SELF, PROPID_ACC_NAME, name.c_str());
        if (!c.desc.empty()) props->SetHwndPropStr(edit_, (DWORD)OBJID_CLIENT, CHILDID_SELF, PROPID_ACC_DESCRIPTION, c.desc.c_str());
    }
    SetFocus(edit_);
    SendMessageW(edit_, EM_SETSEL, selectAll ? 0 : (WPARAM)-1, selectAll ? -1 : 0);
    Invalidate();
}

void Window::EndEdit(bool commit) {
    if (editing_ < 0) return;
    const int i = editing_;
    editing_ = -1;
    if (popup_.ctl == i) ClosePopup(false);
    const int n = GetWindowTextLengthW(edit_);
    std::wstring text(n, L'\0');
    if (n) GetWindowTextW(edit_, text.data(), n + 1);
    ShowWindow(edit_, SW_HIDE);
    if (GetFocus() == edit_) SetFocus(hwnd);
    editLive_.clear();
    if (commit) {
        std::wstring v = Trim(text);
        if (ctls[i].key == L"Color") {
            v = NormalColor(v);
            if (v.empty()) MessageBeep(MB_ICONWARNING);
        }
        if (ctls[i].key == L"DebugTime") {
            v = NormalTime(v);
            if (v.empty()) MessageBeep(MB_ICONWARNING);
        }
        const bool refused = v.empty() && (ctls[i].key == L"Color" || ctls[i].key == L"DebugTime");
        if (!refused && v != ctls[i].value) Write(i, v);
    }
    LoadValues();
    NotifyFocus();
}

int Window::PageCount() const { return (int)pages_.size() - (debug_ ? 0 : 1); }

void Window::SetPage(int p) {
    p = (p + PageCount()) % PageCount();
    if (sub_ >= 0 && p == page_) { CloseSub(false); return; }   // its own nav item: up to the page
    if (p == page_) return;
    if (sub_ >= 0) { sub_ = -1; ctls[crumb_].visible = false; ctls[crumb_].box = {}; subOpener_ = -1; }
    for (auto& c : ctls)   // "Copied" until the page changes
        if (c.action == kCopyReport || c.action == kCopyDigest) c.label = RestLabel(c);
    EndEdit(true);
    ClosePopup(false);
    if (sliderPending_) CommitSlider();
    const bool navFocused = focus_ >= 0 && ctls[focus_].kind == Kind::NavItem;
    const bool pageFocused = focus_ >= 0 && (ctls[focus_].page >= 0 || focus_ == crumb_ || focus_ == allSeen_);
    const bool marked = NavMarker(navTop0_, navBottom0_);   // from where it is now, also half way to another page
    page_ = p;
    scroll_ = 0;
    if (!restoreNote_.empty() || !nameNote_.empty()) { restoreNote_.clear(); nameNote_.clear(); LoadValues(); }
    for (auto& it : pages_[kGeneralPage].items)   // the restore question isn't left open
        if (it.expId && ctls[it.ctls.back()].action == kRestore) it.expanded = it.expUser = false;
    UpdateEnabled();   // "Settings for" is greyed on some pages
    if (marked && !t_.contrast) StartGlide(navMove_, 0, 1, kMarkerSec);   // (high contrast: it only shows on the selected item)
    Layout();
    if (navFocused || pageFocused || (focus_ == 0 && !ctls[0].enabled))
        for (size_t i = 0; i < ctls.size(); ++i)
            if (ctls[i].kind == Kind::NavItem && ctls[i].owner == p) focus_ = (int)i;
    NotifyFocus();
    StartPageAnim(0, kPageRise);
    Invalidate();
    RequestPreview();
    ArmPreviewTimer();
    UiaRaiseStructure(*this, UiaNode::Pane);   // another page's rows
    for (size_t i = 0; i < ctls.size(); ++i)
        if (ctls[i].kind == Kind::NavItem && ctls[i].owner == p) UiaRaiseSelected(*this, (int)i);
}

void Window::ScrollTo(float y) {
    y = std::clamp(y, 0.f, scrollMax_);
    if (y == scroll_) return;
    if (editing_ >= 0) EndEdit(true);
    if (popup_.ctl >= 0) ClosePopup(false);
    scroll_ = y;
    Invalidate();
}

void Window::EnsureVisible(int i) {
    if (i < 0 || ctls[i].page < 0) return;
    const D2D1_RECT_F cr = ContentRect();
    const float viewH = cr.bottom - cr.top;
    const D2D1_RECT_F& card = ctls[i].card;
    if (card.top - 8 < scroll_) ScrollTo(card.top - 8);
    else if (card.bottom + 8 > scroll_ + viewH) ScrollTo(card.bottom + 8 - viewH);
}

void Window::PickColor(int i) {
    Used(ctls[i].key);
    static COLORREF custom[16] = {};
    CHOOSECOLORW cc{ sizeof(cc) };
    cc.hwndOwner = hwnd;
    cc.rgbResult = ParseColor(ctls[i].value, RGB(255, 255, 255));
    cc.lpCustColors = custom;
    cc.Flags = CC_RGBINIT | CC_FULLOPEN | CC_ANYCOLOR;
    if (!ChooseColorW(&cc)) return;
    wchar_t hex[8];
    swprintf_s(hex, L"#%02X%02X%02X", GetRValue(cc.rgbResult), GetGValue(cc.rgbResult), GetBValue(cc.rgbResult));
    if (_wcsicmp(hex, NormalColor(ctls[i].value).c_str()) != 0) Write(i, hex);   // the same colour: no override
}

void Window::OnKey(UINT vk) {
    kbdCues_ = true;
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0, alt = GetKeyState(VK_MENU) < 0;
    if (ctrl && shift && !alt && vk == 'D') { ToggleDebug(); return; }   // the hidden debug menu
    if (popup_.ctl >= 0) {
        const int n = (int)ctls[popup_.ctl].options.size();
        switch (vk) {
        case VK_UP: popup_.hot = std::max(0, popup_.hot - 1); Invalidate(); break;
        case VK_DOWN: if (alt) { ClosePopup(true); break; } popup_.hot = std::min(n - 1, popup_.hot + 1); Invalidate(); break;
        case VK_HOME: popup_.hot = 0; Invalidate(); break;
        case VK_END: popup_.hot = n - 1; Invalidate(); break;
        case VK_RETURN: case VK_SPACE: case VK_TAB: case VK_F4: ClosePopup(true); return;
        case VK_ESCAPE: ClosePopup(false); return;
        }
        if (popup_.ctl >= 0 && popup_.shown > 0 && popup_.shown < n)   // a scrolling list keeps the hot item in view
            popup_.first = std::clamp(std::clamp(popup_.first, popup_.hot - popup_.shown + 1, popup_.hot), 0, n - popup_.shown);
        if (popup_.ctl >= 0) UiaRaisePopupFocus(*this);   // Narrator: the item moved onto
        return;
    }
    if (vk == VK_TAB) {
        if (ctrl) SetPage(page_ + (shift ? -1 : 1));
        else MoveFocus(shift ? -1 : 1);
        return;
    }
    if (ctrl && (vk == VK_PRIOR || vk == VK_NEXT)) { SetPage(page_ + (vk == VK_PRIOR ? -1 : 1)); return; }
    if (vk == VK_ESCAPE) { if (sub_ >= 0) CloseSub(true); else DestroyWindow(hwnd); return; }
    if (alt && vk == VK_LEFT) { if (sub_ >= 0) CloseSub(true); return; }   // Back
    if (vk == VK_BACK && sub_ >= 0 && !ctrl && !alt) { CloseSub(true); return; }
    const int f = focus_;
    const float viewH = ContentRect().bottom - ContentRect().top;
    if (f < 0) {
        if (vk == VK_PRIOR || vk == VK_NEXT) ScrollTo(scroll_ + (vk == VK_PRIOR ? -1 : 1) * (viewH - 48));
        else if (vk == VK_DOWN || vk == VK_UP) MoveFocus(vk == VK_DOWN ? 1 : -1);
        return;
    }
    const Ctl& c = ctls[f];
    switch (c.kind) {
    case Kind::NavItem:
        if (vk == VK_UP || vk == VK_LEFT) SetPage(page_ - 1);
        else if (vk == VK_DOWN || vk == VK_RIGHT) SetPage(page_ + 1);
        else if (vk == VK_HOME) SetPage(0);
        else if (vk == VK_END) SetPage(PageCount() - 1);
        break;
    case Kind::Slider:
        if (!c.enabled) break;
        if (vk == VK_LEFT || vk == VK_DOWN) StepSlider(f, -1, false);
        else if (vk == VK_RIGHT || vk == VK_UP) StepSlider(f, 1, false);
        else if (vk == VK_PRIOR) StepSlider(f, 1, true);
        else if (vk == VK_NEXT) StepSlider(f, -1, true);
        else if (vk == VK_HOME) SetSlider(f, SliderMin(f), false);
        else if (vk == VK_END) SetSlider(f, SliderMax(f), false);
        break;
    case Kind::Chevron:   // Enter and Space toggle it; Left closes, Right opens (an expander), Right opens a sub-page
        if (vk == VK_SPACE || vk == VK_RETURN) Activate(f);
        else if (vk == VK_LEFT && c.subPage < 0) SetExpanded(c.exp, false);
        else if (vk == VK_RIGHT) { if (c.subPage >= 0) OpenSub(c.subPage, f); else SetExpanded(c.exp, true); }
        else if (vk == VK_UP || vk == VK_DOWN) MoveFocus(vk == VK_DOWN ? 1 : -1);
        else if (vk == VK_PRIOR || vk == VK_NEXT) ScrollTo(scroll_ + (vk == VK_PRIOR ? -1 : 1) * (viewH - 48));
        break;
    case Kind::Combo:
        if ((alt && vk == VK_DOWN) || vk == VK_F4 || vk == VK_RETURN || vk == VK_SPACE) OpenPopup(f);
        else if (vk == VK_UP || vk == VK_DOWN) ComboStep(f, vk == VK_UP ? -1 : 1);
        break;
    case Kind::EditCombo:
        if ((alt && vk == VK_DOWN) || vk == VK_F4) OpenPopup(f);
        else if (vk == VK_RETURN || vk == VK_SPACE) StartEdit(f);
        else if (vk == VK_UP || vk == VK_DOWN) MoveFocus(vk == VK_DOWN ? 1 : -1);
        break;
    default:
        if (vk == VK_SPACE || vk == VK_RETURN) Activate(f);
        else if (vk == VK_UP || vk == VK_DOWN) MoveFocus(vk == VK_DOWN ? 1 : -1);
        else if (vk == VK_PRIOR || vk == VK_NEXT) ScrollTo(scroll_ + (vk == VK_PRIOR ? -1 : 1) * (viewH - 48));
        break;
    }
}

void Window::OnMouseDown(float x, float y, bool dbl) {
    (void)dbl;
    kbdCues_ = false;
    if (popup_.ctl >= 0) {
        if (Inside(popup_.rc, x, y)) {
            const int k = (int)((y - popup_.rc.top - 4) / popup_.itemH), o = popup_.first + k;
            if (k >= 0 && k < popup_.shown && o < (int)ctls[popup_.ctl].options.size()) { popup_.hot = o; ClosePopup(true); }
        } else {
            ClosePopup(false);
        }
        return;
    }
    // The scroll bar
    const D2D1_RECT_F cr = ContentRect();
    if (scrollMax_ > 0 && x >= w_ - 16 && y >= cr.top && y < cr.bottom) {
        const float trackH = cr.bottom - cr.top - 8, viewH = cr.bottom - cr.top;
        const float thumbH = std::max(32.f, trackH * viewH / (viewH + scrollMax_));
        const float top = cr.top + 4 + (trackH - thumbH) * (scroll_ / scrollMax_);
        if (y >= top && y < top + thumbH) { thumbDrag_ = true; thumbGrab_ = y - top; SetCapture(hwnd); }
        else ScrollTo(scroll_ + (y < top ? -1 : 1) * (viewH - 48));
        return;
    }
    const int i = HitTest(x, y);
    if (i < 0) { if (editing_ >= 0) EndEdit(true); return; }
    Ctl& c = ctls[i];
    if (!c.enabled) return;
    if (c.kind == Kind::Edit || (c.kind == Kind::EditCombo && x < ViewRect(i).right - 34)) {
        Used(c.key);   // (Tab alone also starts the editing, on the way to somewhere else)
        if (editing_ != i) StartEdit(i, false);
        // place the caret where the click was
        POINT pt{ (LONG)std::lround(x * scale_), (LONG)std::lround(y * scale_) };
        MapWindowPoints(hwnd, edit_, &pt, 1);
        const LRESULT ch = SendMessageW(edit_, EM_CHARFROMPOS, 0, MAKELPARAM(pt.x, pt.y));
        const int pos = LOWORD(ch);
        SendMessageW(edit_, EM_SETSEL, pos, pos);
        return;
    }
    if (editing_ >= 0 && editing_ != i) EndEdit(true);
    SetFocusCtl(i, false);
    pressed_ = i;
    SetCapture(hwnd);
    if (c.kind == Kind::Toggle)   // the knob widens while held (WM_CAPTURECHANGED lets go)
        if (const auto k = knobs_.find(c.id); k != knobs_.end()) StartGlide(k->second.press, At(k->second.press), 1, kPressSec);
    if (c.kind == Kind::Slider) { drag_ = i; SliderFromX(i, x); }
    if (c.kind == Kind::Combo || c.kind == Kind::EditCombo) { pressed_ = -1; ReleaseCapture(); OpenPopup(i); }
}

void Window::OnMouseMove(float x, float y) {
    if (thumbDrag_) {
        const D2D1_RECT_F cr = ContentRect();
        const float trackH = cr.bottom - cr.top - 8, viewH = cr.bottom - cr.top;
        const float thumbH = std::max(32.f, trackH * viewH / (viewH + scrollMax_));
        ScrollTo((y - thumbGrab_ - cr.top - 4) / std::max(1.f, trackH - thumbH) * scrollMax_);
        return;
    }
    if (drag_ >= 0) { SliderFromX(drag_, x); return; }
    int h;
    if (popup_.ctl >= 0) {
        if (Inside(popup_.rc, x, y)) {
            const int k = (int)((y - popup_.rc.top - 4) / popup_.itemH), o = popup_.first + k;
            if (k >= 0 && k < popup_.shown && o < (int)ctls[popup_.ctl].options.size() && o != popup_.hot) {
                popup_.hot = o;
                Invalidate();
                UiaRaisePopupFocus(*this);
            }
        }
        return;
    }
    h = (scrollMax_ > 0 && x >= w_ - 16 && y >= ContentRect().top && y < ContentRect().bottom) ? -100 : HitTest(x, y);
    if (h != hot_) { hot_ = h; Invalidate(); }
    TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
    TrackMouseEvent(&tme);
}

void Window::OnMouseUp(float x, float y) {
    if (GetCapture() == hwnd) ReleaseCapture();
    if (thumbDrag_) { thumbDrag_ = false; Invalidate(); return; }
    if (drag_ >= 0) { drag_ = -1; CommitSlider(); pressed_ = -1; Invalidate(); return; }
    const int i = pressed_;
    pressed_ = -1;
    if (i >= 0 && HitTest(x, y) == i) Activate(i);
}

void Window::OnWheel(int delta) {
    if (popup_.ctl >= 0 && popup_.shown < (int)ctls[popup_.ctl].options.size()) {   // scroll the long list
        const int n = (int)ctls[popup_.ctl].options.size();
        popup_.first = std::clamp(popup_.first - delta * 3 / WHEEL_DELTA, 0, n - popup_.shown);
        POINT pt; GetCursorPos(&pt); ScreenToClient(hwnd, &pt);
        OnMouseMove(pt.x / scale_, pt.y / scale_);
        Invalidate();
        return;
    }
    ScrollTo(scroll_ - delta / (float)WHEEL_DELTA * 48 * 3 / 2);
    POINT pt; GetCursorPos(&pt); ScreenToClient(hwnd, &pt);
    OnMouseMove(pt.x / scale_, pt.y / scale_);
}

void Window::NotifyFocus() {
    if (!hwnd) return;
    if (focus_ >= 0 && editing_ < 0 && GetFocus() == hwnd) UiaRaiseFocus(*this, focus_);
}

void Window::NotifyValue(int i) { if (hwnd) UiaRaiseValue(*this, i); }

// ================================================================== window

LRESULT CALLBACK Window::EditProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Window* w = (Window*)GetPropW(h, L"OverlookSettings");
    if (!w) return DefWindowProcW(h, msg, wp, lp);
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        const bool alt = GetKeyState(VK_MENU) < 0, ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        const int i = w->editing_;
        if (wp == 'D' && ctrl && shift && !alt) {   // the debug menu, also while typing (after this message)
            PostMessageW(w->hwnd, WM_APP_DEBUG, 0, 0);
            return 0;
        }
        if (w->popup_.ctl >= 0 && (wp == VK_UP || wp == VK_DOWN || wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_F4 || wp == VK_TAB)) {
            w->OnKey((UINT)wp);
            return 0;
        }
        switch (wp) {
        case VK_TAB:
            w->EndEdit(true);
            if (ctrl) w->SetPage(w->page_ + (shift ? -1 : 1));
            else PostMessageW(w->hwnd, WM_APP_MOVEFOCUS, shift ? (WPARAM)-1 : 1, 0);
            return 0;
        case VK_RETURN: w->kbdCues_ = true; w->EndEdit(true); return 0;
        case VK_ESCAPE: w->kbdCues_ = true; w->EndEdit(false); return 0;
        case VK_F4:
            if (i >= 0 && w->ctls[i].kind == Kind::EditCombo) { w->OpenPopup(i); return 0; }
            break;
        case VK_DOWN:
            if (alt && i >= 0 && w->ctls[i].kind == Kind::EditCombo) { w->OpenPopup(i); return 0; }
            break;
        }
    }
    if (msg == WM_CHAR && (wp == L'\t' || wp == L'\r' || wp == 0x1B || wp == 0x04)) return 0;   // no beep (0x04: Ctrl+D)
    const WNDPROC base = w->editBase_;
    if (msg == WM_NCDESTROY) { SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)base); RemovePropW(h, L"OverlookSettings"); }
    return CallWindowProcW(base, h, msg, wp, lp);
}

LRESULT CALLBACK Window::Proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Window* w = (Window*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        w = (Window*)((CREATESTRUCTW*)lp)->lpCreateParams;
        w->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)w);
    }
    if (!w) return DefWindowProcW(hwnd, msg, wp, lp);
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (g_win.get() == w) g_win.reset();
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return w->Handle(msg, wp, lp);
}

LRESULT Window::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        dpi_ = (float)GetDpiForWindow(hwnd);
        scale_ = dpi_ / 96.f;
        D2D1_FACTORY_OPTIONS fo{};
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, (void**)d2d_.GetAddressOf());
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dw_.GetAddressOf());
        if (!d2d_ || !dw_) return -1;
        LoadTheme();
        // Layered (and fully opaque): a plain child draws with alpha 0 over the extended frame's Mica.
        edit_ = CreateWindowExW(WS_EX_LAYERED, L"EDIT", L"", WS_CHILD | ES_AUTOHSCROLL | ES_LEFT, 0, 0, 10, 10, hwnd, (HMENU)1, inst_, nullptr);
        SetLayeredWindowAttributes(edit_, 0, 255, LWA_ALPHA);
        SetPropW(edit_, L"OverlookSettings", (HANDLE)this);
        editBase_ = (WNDPROC)SetWindowLongPtrW(edit_, GWLP_WNDPROC, (LONG_PTR)EditProc);
        SendMessageW(edit_, EM_LIMITTEXT, 500, 0);   // the clock reads values up to 511 characters
        CreateFonts();
        RECT rc; GetClientRect(hwnd, &rc);
        w_ = rc.right / scale_; h_ = rc.bottom / scale_;
        BuildControls();
        LoadValues();
        focus_ = -1;
        RequestPreview();
        return 0;
    }
    case WM_SIZE: {
        w_ = LOWORD(lp) / scale_; h_ = HIWORD(lp) / scale_;
        if (hwndRt_) hwndRt_->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        ClosePopup(false);
        if (editing_ >= 0) EndEdit(true);
        Layout();
        Invalidate();
        return 0;
    }
    case WM_GETMINMAXINFO: {
        auto* mm = (MINMAXINFO*)lp;
        const UINT dpi = GetDpiForWindow(hwnd);
        RECT r{ 0, 0, MulDiv(720, dpi, 96), MulDiv(debug_ ? 548 : 508, dpi, 96) };   // (the page list and the buttons under it)
        AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
        mm->ptMinTrackSize = { r.right - r.left, r.bottom - r.top };
        return 0;
    }
    case WM_DPICHANGED: {
        dpi_ = HIWORD(wp);
        scale_ = dpi_ / 96.f;
        EndEdit(true);
        ClosePopup(false);
        ResetTarget();
        CreateFonts();
        SetWindowIcons();
        const RECT* r = (const RECT*)lp;
        SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        Layout();
        Invalidate();
        RequestPreview();   // (the picture is asked for in device pixels)
        return 0;
    }
    case WM_DISPLAYCHANGE:
        SetWindowIcons();   // (the taskbar's one follows the scale of every monitor)
        return 0;
    case WM_SETTINGCHANGE:
        if ((lp && wcscmp((const wchar_t*)lp, L"ImmersiveColorSet") == 0) || wp == SPI_SETHIGHCONTRAST) ThemeChanged();
        return 0;
    case WM_SYSCOLORCHANGE: case WM_THEMECHANGED:
        ThemeChanged();
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd, &ps);
        Paint();
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        const D2D1_COLOR_F bg = t_.contrast ? t_.bg : t_.dark ? Rgb(31, 31, 31) : Rgb(255, 255, 255);
        if (!editBrush_) editBrush_ = CreateSolidBrush(ToRef(bg));
        SetTextColor((HDC)wp, ToRef(t_.text));
        SetBkColor((HDC)wp, ToRef(bg));
        return (LRESULT)editBrush_;
    }
    case WM_COMMAND:
        if ((HWND)lp == edit_ && HIWORD(wp) == EN_KILLFOCUS && editing_ >= 0) EndEdit(true);
        else if ((HWND)lp == edit_ && HIWORD(wp) == EN_CHANGE && editing_ >= 0) {
            const std::wstring& key = ctls[editing_].key;
            if (key == L"DateFormat" || key == L"DateLocale") {
                const int n = GetWindowTextLengthW(edit_);
                editLive_.assign(n, L'\0');
                if (n) GetWindowTextW(edit_, editLive_.data(), n + 1);
                std::wstring locale, format;
                for (auto& c : ctls) { if (c.key == L"DateLocale") locale = c.value; if (c.key == L"DateFormat") format = c.value; }
                Ctl& c = ctls[editing_];
                if (key == L"DateFormat") {
                    const std::wstring s = DateSample(editLive_, locale);
                    c.desc = s.empty() ? L"Not a date picture Windows understands" : L"Today: " + s;
                } else {
                    const std::wstring name = LocaleName(editLive_);
                    c.desc = name.empty() ? L"Not a language Windows knows" : name;
                    for (auto& d : ctls) if (d.key == L"DateFormat") {
                        const std::wstring s = DateSample(format, editLive_);
                        if (!s.empty()) d.desc = L"Today: " + s;
                    }
                }
                Invalidate();
            }
        }
        return 0;
    case WM_APP_MOVEFOCUS + 1: {   // UI Automation Invoke, run outside the UIA call
        const int i = CtlIndex((int)wp);
        if (i >= 0) UiaInvoke(i);
        return 0;
    }
    case WM_APP_DEBUG:   // Ctrl+Shift+D in the edit box
        kbdCues_ = true;
        ToggleDebug();
        return 0;
    case WM_APP_MOVEFOCUS:
        kbdCues_ = true;
        MoveFocus((int)(INT_PTR)wp);
        return 0;
    case WM_TIMER:
        if (wp == TIMER_SLIDER && drag_ < 0) CommitSlider();
        else if (wp == TIMER_SPIN) { KillTimer(hwnd, TIMER_SPIN); Invalidate(); }
        else if (wp == TIMER_PREVIEW) { RequestPreview(); ArmPreviewTimer(); }   // the minute changed
        else if (wp == TIMER_FILE) {   // Overlook.ini couldn't be read: can it now?
            IniDoc d;
            d.Load(iniPath_);
            if (!d.Unread()) { LoadValues(); RequestPreview(); }   // (stops the timer)
        }
        else if (wp == TIMER_THEME) {   // a second look, for a light/dark setting written after its message
            KillTimer(hwnd, TIMER_THEME);
            const bool dark = t_.dark;
            LoadTheme();
            if (t_.dark != dark) ThemeChanged();
        }
        return 0;
    case WM_APP_PREVIEW:
        UpdatePreview();
        return 0;
    case WM_APP_POPUP:   // a drop-down opened: its items are in the tree now, and the hot one has the focus
        if (popup_.ctl == (int)wp) { UiaRaiseStructure(*this, UiaNode::Ctl, (int)wp); UiaRaisePopupFocus(*this); }
        return 0;
    case WM_KEYDOWN: case WM_SYSKEYDOWN:
        if (msg == WM_SYSKEYDOWN && wp != VK_DOWN && wp != VK_LEFT) break;   // Alt+F4 etc. (Alt+Left: back)
        OnKey((UINT)wp);
        return 0;
    case WM_SYSCHAR:
        break;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        SetFocus(hwnd);
        OnMouseDown(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_, msg == WM_LBUTTONDBLCLK);
        Invalidate();
        return 0;
    case WM_MOUSEMOVE: OnMouseMove(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_); return 0;
    case WM_LBUTTONUP: OnMouseUp(GET_X_LPARAM(lp) / scale_, GET_Y_LPARAM(lp) / scale_); return 0;
    case WM_MOUSELEAVE: if (hot_ != -1 && !thumbDrag_) { hot_ = -1; Invalidate(); } return 0;
    case WM_MOUSEWHEEL: OnWheel(GET_WHEEL_DELTA_WPARAM(wp)); return 0;
    case WM_XBUTTONUP:   // the mouse's Back button leaves a sub-page
        if (GET_XBUTTON_WPARAM(wp) == XBUTTON1 && sub_ >= 0) CloseSub(true);
        return TRUE;
    case WM_CAPTURECHANGED:
        if (drag_ >= 0) { drag_ = -1; CommitSlider(); }
        thumbDrag_ = false;
        for (auto& k : knobs_) if (k.second.press.to > 0) StartGlide(k.second.press, At(k.second.press), 0, kPressSec);
        return 0;
    case WM_SETFOCUS: Invalidate(); NotifyFocus(); return 0;
    case WM_KILLFOCUS: Invalidate(); return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) ClosePopup(false);
        else if (ReadProfiles()) LoadValues();   // a file put into the folder or taken out meanwhile, in Explorer say
        if (LOWORD(wp) != WA_INACTIVE && editing_ >= 0) { SetFocus(edit_); return 0; }
        break;
    case WM_GETOBJECT:
        return UiaGetObject(*this, wp, lp);
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (sliderPending_) CommitSlider();
        if (editing_ >= 0) EndEdit(true);
        KillTimer(hwnd, TIMER_SLIDER);
        KillTimer(hwnd, TIMER_PREVIEW);
        KillTimer(hwnd, TIMER_SPIN);
        KillTimer(hwnd, TIMER_FILE);
        prev_ = Preview();
        if (host_.previewDone) host_.previewDone();
        UiaDetach(*this);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// app.ico at exactly `px` pixels. It has a picture for every usual display scaling, so nothing is resized.
static HICON LoadAppIcon(int px) {
    return (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, px, px, LR_DEFAULTCOLOR);
}

// The title bar's icon and the taskbars', which Windows draws at 16 and 24 px times the scaling. With only the
// class icon (32 px times the scaling) it would shrink that one, and blur it.
void Window::SetWindowIcons() {
    const HICON was[] = { icons_[0], icons_[1] };
    icons_[0] = LoadAppIcon(MulDiv(16, (int)dpi_, 96));
    int grid = 1;
    icons_[1] = LoadAppIcon(SharedIconSize(24, grid));
    SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icons_[0]);
    SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)icons_[1]);
    for (HICON h : was) if (h) DestroyIcon(h);
}

// The app icon, drawn pixel for pixel in the square `r`.
void Window::DrawAppIcon(const D2D1_RECT_F& r) {
    if (!appIcon_) {
        const int px = (int)std::lround((r.right - r.left) * scale_);
        HICON icon = LoadAppIcon(px);
        ICONINFO ii{};
        if (!icon || !GetIconInfo(icon, &ii)) { if (icon) DestroyIcon(icon); return; }
        BITMAPINFO bi{};
        bi.bmiHeader = { sizeof(BITMAPINFOHEADER), px, -px, 1, 32, BI_RGB };
        std::vector<BYTE> bits((size_t)px * px * 4);
        HDC dc = GetDC(nullptr);
        const bool ok = GetDIBits(dc, ii.hbmColor, 0, px, bits.data(), &bi, DIB_RGB_COLORS) == px;
        ReleaseDC(nullptr, dc);
        if (ii.hbmColor) DeleteObject(ii.hbmColor);
        if (ii.hbmMask) DeleteObject(ii.hbmMask);
        DestroyIcon(icon);
        if (!ok) return;
        for (size_t i = 0; i < bits.size(); i += 4)   // icons have straight alpha, Direct2D wants it premultiplied
            for (int c = 0; c < 3; ++c) bits[i + c] = (BYTE)((bits[i + c] * bits[i + 3] + 127) / 255);
        rt_->CreateBitmap(D2D1::SizeU(px, px), bits.data(), px * 4,
                          D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi_, dpi_),
                          &appIcon_);
        if (!appIcon_) return;
    }
    const D2D1_RECT_F to{ Snap(r.left), Snap(r.top), Snap(r.left) + (r.right - r.left), Snap(r.top) + (r.bottom - r.top) };
    rt_->DrawBitmap(appIcon_.Get(), to, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

bool Window::Create() {
    iniPath_ = IniPath();
    new_ = NewSettingKeys();
    WNDCLASSEXW wc{ sizeof(wc) };
    if (!GetClassInfoExW(inst_, kClass, &wc)) {
        wc = { sizeof(wc) };
        wc.style = CS_DBLCLKS;
        wc.lpfnWndProc = Proc;
        wc.hInstance = inst_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(inst_, MAKEINTRESOURCEW(1));
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
    }
    const RECT pos = Placement();
    hwnd = CreateWindowExW(0, kClass, L"Overlook", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, pos.left, pos.top,
                           pos.right - pos.left, pos.bottom - pos.top, nullptr, nullptr, inst_, this);
    if (!hwnd) return false;
    SetWindowIcons();
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);
    return true;
}

// Where the window opens: on the monitor with the mouse (the tray icon's), below where the clock
// sits. GetCursorPos fails while another desktop has the input (the lock screen, a UAC prompt):
// then the monitor of the window in front, else the primary one.
HMONITOR Window::TargetMonitor() {
    POINT pt;
    if (GetCursorPos(&pt)) return MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    if (HWND fg = GetForegroundWindow()) return MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY);
    return MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
}

RECT Window::Placement() {
    HMONITOR mon = TargetMonitor();
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
    const RECT& wa = mi.rcWork;
    RECT r{ 0, 0, MulDiv(1000, dx, 96), MulDiv(720, dx, 96) };
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, FALSE, 0, dx);
    int w = r.right - r.left, h = r.bottom - r.top;
    const int screenH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    int y = mi.rcMonitor.top + screenH * 34 / 100;   // under the clock's date, time and weather
    if (y + h > wa.bottom - 8) {
        const int minH = MulDiv(520, dx, 96);
        h = std::max(minH, (int)(wa.bottom - 8 - y));
        y = std::max((int)wa.top + 8, (int)(wa.bottom - 8 - h));
    }
    w = std::min(w, (int)(wa.right - wa.left - 16));
    const int x = wa.left + ((wa.right - wa.left) - w) / 2;
    return RECT{ x, y, x + w, y + h };
}

// ================================================================== live preview

// The Look page shows the desktop clock as it is on its monitor, the Screensaver page the screensaver. The
// host draws the picture (a monitor, wallpaper and clock, at exactly the pixel size asked for) and this
// window shows it in a monitor-shaped bezel on whole device pixels, with a caption beside it. It is asked
// for after the window opens (a placeholder bezel shows until then), and again, coalesced into one posted
// message, after each reload and redraw of the clocks, when the scope or page changes, on the minute, and
// when the size changes (resize, DPI).
int Window::PreviewKind() const {
    if (sub_ >= 0) return 0;
    return page_ == kLookPage ? 1 : page_ == kSaverPage ? 2 : 0;
}

// The last picture is the desktop clock's, on the monitor these settings are for.
bool Window::PreviewIsDesktop() const {
    const MonitorInfo* m = PreviewMonitor();
    return prev_.kind == 1 && m && prev_.mon == m->handle;
}

const MonitorInfo* Window::PreviewMonitor() const {
    if (scope_ >= 0 && scope_ < (int)scopes_.size()) {
        const int m = scopes_[scope_].mon;
        if (m >= 0 && m < (int)monitors_.size()) return &monitors_[m].mon;
    }
    for (auto& m : monitors_) if (m.mon.primary) return &m.mon;
    return monitors_.empty() ? nullptr : &monitors_[0].mon;
}

std::wstring Window::PreviewName() const {
    const MonitorInfo* m = PreviewMonitor();
    if (!m) return L"Monitor";
    if (m->primary) return L"Primary monitor";
    return m->name.empty() ? m->device : m->name;
}

const Item* Window::PreviewItem() const {
    for (auto& it : Cur().items) if (it.noteKind == kPreview && !Empty(it.rc)) return &it;
    return nullptr;
}

// The bezel (7 DIP of near-black frame, outside radius 12, inside 6) bottom-left in the item's rect `r`,
// around the monitor's aspect fitted into 248 DIP tall and at most 440 DIP wide, all on whole device pixels.
bool Window::PreviewGeo(const D2D1_RECT_F& r, PrevGeo& g) const {
    if (Empty(r)) return false;
    const float pad = std::round(7 * scale_);   // device px
    const float avail = r.right - r.left;
    float bezW = std::min(440.f, avail);
    if (avail - bezW < 22 + 150) bezW = std::min(bezW, std::max(240.f, avail - 22 - 150));   // room for the caption
    const float maxW = std::max(40.f, bezW - 2 * pad / scale_), maxH = 248;
    double mw = 16, mh = 9;
    if (const MonitorInfo* m = PreviewMonitor()) {
        mw = std::max(1L, m->rc.right - m->rc.left);
        mh = std::max(1L, m->rc.bottom - m->rc.top);
    }
    float w = maxW, h = (float)(w * mh / mw);
    if (h > maxH) { h = maxH; w = (float)(h * mw / mh); }
    g.pw = (UINT)std::max(1L, lround(w * scale_));
    g.ph = (UINT)std::max(1L, lround(h * scale_));
    const float L = std::round(r.left * scale_), B = std::round(r.bottom * scale_);
    const float bw = g.pw + 2 * pad, bh = g.ph + 2 * pad;
    g.bezel = { L / scale_, (B - bh) / scale_, (L + bw) / scale_, B / scale_ };
    g.screen = { (L + pad) / scale_, (B - bh + pad) / scale_, (L + pad + g.pw) / scale_, (B - pad) / scale_ };
    return true;
}

void Window::RequestPreview() {
    if (!hwnd || !host_.preview || previewPosted_ || !PreviewKind()) return;
    previewPosted_ = true;
    PostMessageW(hwnd, WM_APP_PREVIEW, 0, 0);
}

void Window::UpdatePreview() {
    previewPosted_ = false;
    const int kind = PreviewKind();
    const Item* it = PreviewItem();
    const MonitorInfo* mon = PreviewMonitor();
    PrevGeo g;
    if (!kind || !it || !mon || !host_.preview || !PreviewGeo(it->rc, g)) return;
    SettingsPreview out;
    if (!host_.preview(mon->handle, kind == 2, g.pw, g.ph, out) || !out.w || !out.h || out.pbgra.size() < (size_t)out.pitch * out.h)
        return;   // (what was shown stays, if it still fits)
    // The first picture of this monitor and kind fades in; later ones replace it at once, so it keeps up with a slider.
    if (prev_.bits.empty() || prev_.kind != kind || prev_.mon != mon->handle) StartGlide(previewIn_, 0, 1, kPreviewSec);
    prev_.bits = std::move(out.pbgra);
    prev_.w = out.w; prev_.h = out.h; prev_.pitch = out.pitch;
    prev_.kind = kind;
    prev_.mon = mon->handle;
    prev_.effect = out.effect;
    prev_.bmp.Reset();
    if (kind == 1) SetFaint(out.faintClock, out.faintLines, out.linesAt);
    Invalidate();
}

// The caution under Opacity and the lines that tell what the wallpaper made of it.
void Window::SetFaint(bool clock, bool lines, int linesAt) {
    const bool nothing = !clock && !lines && !linesAt && !prev_.faintClock && !prev_.faintLines && !prev_.linesAt;
    prev_.faintClock = clock; prev_.faintLines = lines; prev_.linesAt = linesAt;
    if (nothing) return;
    const bool listen = UiaListening(*this);   // (a screen reader is told of a note that came or went)
    std::vector<long long> before;
    if (listen) before = UiaSig();
    UpdateSummaries();
    Layout();
    if (listen && UiaSig() != before) UiaRaiseStructure(*this, UiaNode::Root);
}

void Window::CheckPreviewSize() {
    const Item* it = PreviewItem();
    PrevGeo g;
    if (it && host_.preview && PreviewGeo(it->rc, g) && (g.pw != prev_.w || g.ph != prev_.h)) RequestPreview();
}

void Window::ArmPreviewTimer() {   // just past the minute, as the clock's own timer is
    if (!hwnd) return;
    if (!PreviewKind() || !host_.preview) { KillTimer(hwnd, TIMER_PREVIEW); return; }
    SYSTEMTIME t; GetLocalTime(&t);
    SetTimer(hwnd, TIMER_PREVIEW, (UINT)((59 - t.wSecond) * 1000 + (1000 - t.wMilliseconds) + 200), nullptr);
}

void Window::DrawPreview(const D2D1_RECT_F& r) {
    PrevGeo g;
    if (!PreviewGeo(r, g)) return;
    const MonitorInfo* mon = PreviewMonitor();
    const int kind = PreviewKind();
    const bool have = !prev_.bits.empty() && prev_.kind == kind && prev_.mon == (mon ? mon->handle : nullptr);
    const float px = 1 / scale_;
    StrokeRound(Inflate(g.bezel, px, px), 13, t_.contrast ? t_.text : t_.cardStroke);
    FillRound(g.bezel, 12, Rgb(10, 10, 11));
    bool drawn = false;
    if (have) {
        if (!prev_.bmp)
            rt_->CreateBitmap(D2D1::SizeU(prev_.w, prev_.h), prev_.bits.data(), prev_.pitch,
                              D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi_, dpi_),
                              &prev_.bmp);
        if (prev_.bmp) {   // 1 bitmap px = 1 device px when it is the size asked for (a stale size is stretched until the new one arrives)
            const bool exact = prev_.w == g.pw && prev_.h == g.ph;
            const float sx = (g.screen.right - g.screen.left) / (prev_.w / scale_), sy = (g.screen.bottom - g.screen.top) / (prev_.h / scale_);
            ComPtr<ID2D1BitmapBrush> br;
            rt_->CreateBitmapBrush(prev_.bmp.Get(),
                D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
                                            exact ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR),
                D2D1::BrushProperties(1.f, D2D1::Matrix3x2F::Scale(sx, sy) * D2D1::Matrix3x2F::Translation(g.screen.left, g.screen.top)), &br);
            if (br) {
                if (Moving(previewIn_)) {
                    FillRound(g.screen, 6, Rgb(28, 28, 38));
                    br->SetOpacity(At(previewIn_));
                }
                rt_->FillRoundedRectangle(D2D1::RoundedRect(g.screen, 6, 6), br.Get());
                drawn = true;
            }
        }
    }
    if (!drawn) FillRound(g.screen, 6, Rgb(28, 28, 38));   // placeholder until the first picture arrives

    // The caption, bottom-aligned with the bezel: the monitor, what this is, and the effect chip.
    const float x0 = g.bezel.right + 22, w = r.right - x0;
    if (w < 100) return;
    const std::wstring desc = kind == 2 ? L"Screensaver preview, without the drift." : L"Live preview on this monitor's wallpaper.";
    const std::wstring chip = kind == 1 && have && !prev_.effect.empty() ? prev_.effect + L" effect on, not shown here" : std::wstring();
    float y = g.bezel.bottom - 2;
    if (!chip.empty()) {
        const float cw = std::min(w, 10 + 12 + 6 + TextWidth(chip, caption_.Get()) + 10);
        const D2D1_RECT_F cr{ x0, y - 24, x0 + cw, y };
        FillRound(cr, 12, t_.selFill);
        const wchar_t cloud[2] = { 0xE753, 0 };
        DrawText(cloud, iconSmall_.Get(), { x0 + 10, cr.top, x0 + 22, cr.bottom }, t_.text, DWRITE_TEXT_ALIGNMENT_CENTER);
        DrawText(chip, caption_.Get(), { x0 + 28, cr.top, x0 + cw - 6, cr.bottom }, t_.text, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        y -= 24 + 6;
    }
    const float dh = TextHeight(dw_.Get(), desc, caption_.Get(), w);
    DrawText(desc, caption_.Get(), { x0, y - dh, x0 + w, y }, t_.text2, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    y -= dh + 6;
    DrawText(PreviewName(), body_.Get(), { x0, y - 20, x0 + w, y }, t_.text);
}

void Window::Reloaded() {
    RequestPreview();   // (also while a slider is dragged: the picture follows each commit)
    if (sliderPending_ || drag_ >= 0) return;   // our own write is on its way back
    LoadValues();
}

// ================================================================== --settings-shot

// Every page drawn offscreen (a WIC bitmap target, the opaque palette, 125 % scale, 1000 DIP wide and as tall
// as the page) into <dir>\settings-<name>.png, for looking at the restyle without a window or a running clock.
// The content is made up: the ini is built in memory (Oslo as the city, two monitors, Monitor 2 with a few
// settings of its own) and nothing is read from or written to the user's files. Later stages add their
// sub-pages and variants to kJobs.
namespace {

std::vector<MonitorInfo> ShotMons() {
    MonitorInfo a, b;
    a.handle = (HMONITOR)1; a.rc = { 0, 0, 2560, 1440 }; a.dpi = 120; a.primary = true; a.device = L"\\\\.\\DISPLAY1"; a.name = L"Monitor 1";
    b.handle = (HMONITOR)2; b.rc = { 2560, 0, 5120, 1440 }; b.dpi = 120; b.device = L"\\\\.\\DISPLAY2"; b.name = L"Monitor 2";
    return { a, b };
}

std::vector<SettingsMonitor> ShotSettingsMonitors() {
    std::vector<SettingsMonitor> out;
    for (auto& m : ShotMons()) { SettingsMonitor s; s.mon = m; s.id = m.name; out.push_back(s); }
    return out;
}

bool SavePng(IWICImagingFactory* wic, IWICBitmap* bmp, const std::wstring& path) {
    ComPtr<IWICStream> st;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> fr;
    ComPtr<IPropertyBag2> pb;
    if (FAILED(wic->CreateStream(&st)) || FAILED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) || FAILED(enc->Initialize(st.Get(), WICBitmapEncoderNoCache))) return false;
    if (FAILED(enc->CreateNewFrame(&fr, &pb)) || FAILED(fr->Initialize(pb.Get()))) return false;
    UINT w = 0, h = 0;
    bmp->GetSize(&w, &h);
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppPBGRA;
    if (FAILED(fr->SetSize(w, h)) || FAILED(fr->SetPixelFormat(&pf)) || FAILED(fr->WriteSource(bmp, nullptr))) return false;
    return SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
}

}   // namespace

int Window::Shot(const std::wstring& dir, bool light) {
    shot_ = true;
    forceTheme_ = light ? 1 : 0;
    dpi_ = 120; scale_ = 1.25f;
    D2D1_FACTORY_OPTIONS fo{};
    D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &fo, (void**)d2d_.GetAddressOf());
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dw_.GetAddressOf());
    ComPtr<IWICImagingFactory> wic;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (!d2d_ || !dw_ || !wic) return 1;
    LoadTheme();
    CreateFonts();
    w_ = 1000; h_ = 720;
    BuildControls();
    allMons_ = ShotMons();
    // expand: -1 as the settings say, 0 every expander closed, 1 every expander open. sub: a sub-page of that page.
    // chevrons: keyboard focus on the first chevron and the mouse over the second (focus ring, hover).
    static const struct { const wchar_t* name; int page; bool monitor2, debug, hoverCards; int expand; int sub; bool chevrons; bool popup; } kJobs[] = {
        { L"clock", 0, false, false, false, -1, -1, false },       { L"look", 1, false, false, false, -1, -1, false },
        { L"weather", 2, false, false, false, -1, -1, true },      { L"nowplaying", 3, false, false, false, -1, -1, false },
        { L"general", 5, false, false, false, -1, -1, false },     { L"screensaver", 4, false, false, false, -1, -1, false },
        { L"about", 6, false, false, true, -1, -1, false },        { L"debug", 7, false, true, false, -1, -1, false },
        { L"clock-monitor2", 0, true, false, false, -1, -1, false }, { L"look-monitor2", 1, true, false, false, -1, -1, false },
        { L"weather-effects", 2, false, false, false, -1, kSubWeatherEffects, false },
        { L"weather-line", 2, false, false, false, -1, kSubWeatherLine, false },
        { L"weather-effects-forced", 2, false, false, false, -1, kSubWeatherEffects, false },
        { L"debug-forced", 7, false, true, false, -1, -1, false },
        { L"debug-time", 7, false, true, false, -1, -1, false },
        { L"clock-unread", 0, false, false, false, -1, -1, false },   // the Overlook.ini note, alone and above the debug strip
        { L"debug-notsaved", 7, false, true, false, -1, -1, false },
        { L"weather-collapsed", 2, false, false, false, 0, -1, false },
        { L"weather-expanded", 2, false, false, false, 1, -1, false },
        { L"weather-monitor2", 2, true, false, false, -1, -1, false },
        { L"weather-popup", 2, false, false, false, -1, -1, false, true },
        { L"clock-popup", 0, true, false, false, -1, -1, false, true },
        { L"general-expanded", 5, false, false, false, 1, -1, false },
        { L"screensaver-expanded", 4, false, false, false, 1, -1, false },
        { L"clock-expanded", 0, false, false, false, 1, -1, false },
        { L"look-expanded", 1, false, false, false, 1, -1, false },
        { L"look-monitor2-expanded", 1, true, false, false, 1, -1, false },
        { L"look-faint", 1, false, false, false, 1, -1, false },    // the caution under Opacity
        { L"look-raised", 1, false, false, false, 1, -1, false },   // the small lines made stronger for the wallpaper
        { L"general-monitor2", 5, true, false, false, -1, -1, false },   // "Settings for" is greyed
        { L"nowplaying-expanded", 3, true, false, false, 1, -1, false },
        { L"weather-effects-expanded", 2, true, false, false, 1, kSubWeatherEffects, false },
        { L"weather-line-expanded", 2, false, false, false, 1, kSubWeatherLine, false },
        // after an update: pages, closed cards and settings marked as new, beside a monitor's own values
        { L"weather-new", 2, false, false, false, 0, -1, false },
        { L"weather-effects-new", 2, false, false, false, -1, kSubWeatherEffects, false },
        { L"weather-line-monitor2-new", 2, true, false, false, -1, kSubWeatherLine, false },
        { L"nowplaying-new", 3, false, false, false, 1, -1, false },
        { L"nowplaying-collapsed-new", 3, false, false, false, 0, -1, false },
        { L"general-new", 5, false, false, false, -1, -1, false },
    };
    int failed = 0;
    for (auto& job : kJobs) {
        IniDoc d;   // made-up content: nothing from the user's Overlook.ini
        d.Set(L"Clock", L"WeatherCity", L"Oslo");
        d.Set(L"Clock", L"ShowWeather", L"1");
        d.Set(L"Clock", L"WeatherEffects", L"1");
        d.Set(L"Clock", L"NowPlaying", L"1");
        if (job.debug) d.Set(L"Clock", L"DebugMode", L"1");
        if (wcsstr(job.name, L"-time")) d.Set(L"Clock", L"DebugTimeOn", L"1");
        if (wcsstr(job.name, L"-forced")) d.Set(L"Clock", L"WeatherEffectsForce", L"thunder");   // the caution notes
        d.Set(L"Monitor 2", L"Hour24", L"0");
        d.Set(L"Monitor 2", L"Opacity", L"60");
        d.Set(L"Monitor 2", L"Tint", L"30");
        d.Set(L"Monitor 2", L"NightDim", L"1");
        d.Set(L"Monitor 2", L"RainThreshold", L"40");
        new_.clear();
        if (wcsstr(job.name, L"-new")) new_ = NewKeys({ L"0.6.0", L"0.5.0", {} });
        doc_ = d;
        iniUnread_ = wcsstr(job.name, L"-unread") != nullptr;
        notSaved_ = wcsstr(job.name, L"-notsaved") != nullptr;
        scope_ = 0;
        popup_ = Popup();
        focus_ = hot_ = -1;
        kbdCues_ = false;
        page_ = job.page;
        scroll_ = 0;
        sub_ = job.sub;
        ctls[crumb_].visible = sub_ >= 0;
        if (sub_ >= 0) ctls[crumb_].label = pages_[page_].name;
        for (auto* v : { &pages_, &subs_ })   // (the window keeps these for its life: start each job fresh)
            for (auto& pg : *v) for (auto& it : pg.items) it.expUser = false;
        LoadValues();
        if (job.monitor2) { scope_ = 2; LoadValues(); }
        if (job.expand >= 0) {
            for (auto* v : { &pages_, &subs_ })
                for (auto& pg : *v) for (auto& it : pg.items) if (it.expId) { it.expanded = job.expand == 1; it.expUser = true; }
        }
        if (job.chevrons) {
            kbdCues_ = true;
            int n = 0;
            for (size_t i = 0; i < ctls.size(); ++i)
                if (ctls[i].page == ActivePage() && ctls[i].kind == Kind::Chevron) {
                    if (n == 0) focus_ = (int)i;
                    if (n == 1) hot_ = (int)i;
                    ++n;
                }
        }
        if (job.hoverCards) {   // a focused card and a hovered one
            kbdCues_ = true;
            int n = 0;
            for (size_t i = 0; i < ctls.size(); ++i)
                if (ctls[i].page == ActivePage() && ctls[i].kind == Kind::Link && ctls[i].look == LinkLook::Card) {
                    if (n == 0) focus_ = (int)i;
                    if (n == 1) hot_ = (int)i;
                    ++n;
                }
        }
        prev_ = Preview();
        auto fit = [&] {
            h_ = 720;
            Layout();
            h_ = std::max(720.f, kTitleH + Cur().height + (debug_ ? kFooterH : 0) + fileNoteH_);
            Layout();
        };
        fit();
        UpdatePreview();   // (synchronously: the picture is part of the shot)
        if (wcsstr(job.name, L"-faint")) { SetFaint(false, true, 0); fit(); }
        if (wcsstr(job.name, L"-raised")) SetFaint(false, false, 90);
        if (job.popup)   // the first drop-down on the page, open
            for (size_t i = 1; i < ctls.size(); ++i)
                if ((ctls[i].kind == Kind::Combo || ctls[i].kind == Kind::EditCombo) && Shown(ctls[i]) && ctls[i].page == ActivePage()) { focus_ = (int)i; OpenPopup((int)i); break; }
        {   // UI Automation: walk the providers over this state; the tree is saved beside the picture
            std::wstring rep;
            if (UiaSelfCheck(*this, rep) > 0) ++failed;
            static const unsigned char kBom[3] = { 0xEF, 0xBB, 0xBF };   // UTF-8 with a BOM, so editors show the quotes right
            std::vector<char> txt(kBom, kBom + 3);
            const int n8 = WideCharToMultiByte(CP_UTF8, 0, rep.c_str(), (int)rep.size(), nullptr, 0, nullptr, nullptr);
            txt.resize(3 + n8);
            WideCharToMultiByte(CP_UTF8, 0, rep.c_str(), (int)rep.size(), txt.data() + 3, n8, nullptr, nullptr);
            WriteFileReplace(dir + L"\\settings-" + job.name + L"-uia.txt", txt);
        }
        const UINT pw = (UINT)std::lround(w_ * scale_), ph = (UINT)std::lround(h_ * scale_);
        ComPtr<IWICBitmap> bmp;
        ResetTarget();
        if (FAILED(wic->CreateBitmap(pw, ph, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bmp))) { ++failed; continue; }
        ComPtr<ID2D1RenderTarget> rt;
        if (FAILED(d2d_->CreateWicBitmapRenderTarget(bmp.Get(), D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                       D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi_, dpi_), &rt))) { ++failed; continue; }
        rt_ = rt;
        rt_->CreateSolidColorBrush(t_.text, &brush_);
        rt_->BeginDraw();
        DrawFrame();
        if (FAILED(rt_->EndDraw())) { ++failed; continue; }
        const std::wstring path = dir + L"\\settings-" + job.name + L".png";
        if (!SavePng(wic.Get(), bmp.Get(), path)) ++failed;
    }
    UiaDetach(*this);
    return failed ? 1 : 0;
}

}   // namespace sw

void OpenSettingsWindow(HINSTANCE inst, const SettingsHost& host) {
    using sw::g_win;
    if (g_win && g_win->hwnd) {
        HWND h = g_win->hwnd;
        if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
        // Already open on another monitor: brought to the one with the mouse, as a new window would be.
        if (MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) != sw::Window::TargetMonitor() && !IsZoomed(h)) {
            const RECT r = sw::Window::Placement();
            SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        SetForegroundWindow(h);
        return;
    }
    g_win = std::make_unique<sw::Window>(inst, host);
    if (!g_win->Create()) g_win.reset();
}

void SettingsWindowReloaded() {
    if (sw::g_win && sw::g_win->hwnd) sw::g_win->Reloaded();
}

void SettingsWindowPreviewDirty() {
    if (sw::g_win && sw::g_win->hwnd) sw::g_win->RequestPreview();
}

void CloseSettingsWindow() {
    if (sw::g_win && sw::g_win->hwnd) DestroyWindow(sw::g_win->hwnd);
}

std::vector<SettingsBinding> SettingsWindowBindings() {
    sw::Window w(nullptr, SettingsHost{});
    return w.Bindings();
}

int RunSettingsShot(const std::wstring& dir, bool light, bool (*preview)(HMONITOR, bool, UINT, UINT, SettingsPreview&)) {
    SettingsHost host;
    host.monitors = sw::ShotSettingsMonitors;
    host.preview = preview;
    sw::Window w(nullptr, host);
    return w.Shot(dir, light);
}
