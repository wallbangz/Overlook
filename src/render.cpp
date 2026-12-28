#include "render.h"
#include "roll.h"
#include "icons.h"
#include "wallpaper.h"
#include "weatherfx.h"
#include "weatherline.h"
#include "../res/resource.h"
#include <d2d1_1helper.h>
#include <d3d11.h>
#include <cmath>
#include <algorithm>
#include <initializer_list>
#include <numeric>
#include <vector>

// The embedded font data lives in the image's resource section for the life of the process, so
// the in-memory loader can reference it without copying. DirectWrite requires a non-null owner
// object for that; this one has no state.
namespace {
struct StaticOwner : IUnknown {
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown)) { *ppv = this; return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
} g_fontOwner;

bool ResourceBytes(int id, const void*& data, UINT32& size) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!r) return false;
    HGLOBAL g = LoadResource(nullptr, r);
    if (!g) return false;
    data = LockResource(g);
    size = SizeofResource(nullptr, r);
    return data && size;
}

D2D1_COLOR_F ToColor(COLORREF c, float a) {
    return D2D1::ColorF(GetRValue(c) / 255.f, GetGValue(c) / 255.f, GetBValue(c) / 255.f, a);
}
}  // namespace

bool ClockRenderer::Init() {
    D2D1_FACTORY_OPTIONS opt{};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opt,
                                 reinterpret_cast<void**>(d2d_.GetAddressOf())))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory5),
                                   reinterpret_cast<IUnknown**>(dw_.GetAddressOf())))) return false;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic_)))) return false;

    // Private font collection from the RCDATA resources (never installed, invisible to other apps).
    if (FAILED(dw_->CreateInMemoryFontFileLoader(&loader_))) return false;
    if (FAILED(dw_->RegisterFontFileLoader(loader_.Get()))) return false;
    ComPtr<IDWriteFontSetBuilder1> builder;
    if (FAILED(dw_->CreateFontSetBuilder(&builder))) return false;
    for (int id : { IDR_FONT_TIME, IDR_FONT_DATE }) {
        const void* data; UINT32 size;
        if (!ResourceBytes(id, data, size)) { Log(L"font resource %d missing", id); return false; }
        ComPtr<IDWriteFontFile> file;
        if (FAILED(loader_->CreateInMemoryFontFileReference(dw_.Get(), data, size, &g_fontOwner, &file))) return false;
        if (FAILED(builder->AddFontFile(file.Get()))) return false;
    }
    ComPtr<IDWriteFontSet> set;
    if (FAILED(builder->CreateFontSet(&set))) return false;
    if (FAILED(dw_->CreateFontCollectionFromFontSet(set.Get(), &fonts_))) return false;

    // Find the family name DirectWrite assigned to each weight (Bold = time, Medium = date).
    for (UINT32 f = 0; f < fonts_->GetFontFamilyCount(); ++f) {
        ComPtr<IDWriteFontFamily> fam; fonts_->GetFontFamily(f, &fam);
        ComPtr<IDWriteLocalizedStrings> names; fam->GetFamilyNames(&names);
        wchar_t name[128] = L""; names->GetString(0, name, ARRAYSIZE(name));
        for (UINT32 i = 0; i < fam->GetFontCount(); ++i) {
            ComPtr<IDWriteFont> font; fam->GetFont(i, &font);
            Log(L"font: family='%s' weight=%d", name, (int)font->GetWeight());
            if (font->GetWeight() == DWRITE_FONT_WEIGHT_BOLD)   { timeFamily_ = name; font->GetMetrics(&timeMetrics_); }
            if (font->GetWeight() == DWRITE_FONT_WEIGHT_MEDIUM) { dateFamily_ = name; font->GetMetrics(&dateMetrics_); }
        }
    }
    return !timeFamily_.empty() && !dateFamily_.empty();
}

ComPtr<IDWriteTextLayout> ClockRenderer::MakeLayout(const std::wstring& text, const std::wstring& family, DWRITE_FONT_WEIGHT w,
                                                    float size, float trackingPct, const std::wstring& features) {
    ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(dw_->CreateTextFormat(family.c_str(), fonts_.Get(), w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                     size, L"en-us", &fmt))) return nullptr;
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw_->CreateTextLayout(text.c_str(), (UINT32)text.size(), fmt.Get(), 100000.f, 10000.f, &layout))) return nullptr;

    // Tracking on every character except the last, so the line stays optically centred.
    ComPtr<IDWriteTextLayout1> l1;
    if (trackingPct != 0 && text.size() > 1 && SUCCEEDED(layout.As(&l1)))
        l1->SetCharacterSpacing(0, size * trackingPct / 100.f, 0, { 0, (UINT32)text.size() - 1 });

    if (!features.empty()) {
        ComPtr<IDWriteTypography> typo;
        if (SUCCEEDED(dw_->CreateTypography(&typo))) {
            size_t i = 0;
            while (i < features.size()) {
                size_t j = features.find(L',', i);
                std::wstring tag = features.substr(i, j == std::wstring::npos ? std::wstring::npos : j - i);
                tag.erase(std::remove_if(tag.begin(), tag.end(), iswspace), tag.end());
                if (tag.size() == 4)
                    typo->AddFontFeature({ (DWRITE_FONT_FEATURE_TAG)DWRITE_MAKE_OPENTYPE_TAG(tag[0], tag[1], tag[2], tag[3]), 1 });
                if (j == std::wstring::npos) break;
                i = j + 1;
            }
            layout->SetTypography(typo.Get(), { 0, (UINT32)text.size() });
        }
    }
    return layout;
}

namespace {
// Room on each side of every inline icon, as a fraction of the cap height (on top of the space
// characters around it), so icons and text keep the same gaps whatever the icon.
constexpr float kIconPad = 0.06f;   // just keeps ink off its neighbours: the en/em spaces do the spacing
// Room the frame keeps on each side so CentreLines can move a line by its ink (DIPs).
constexpr float kLineSlackDip = 6.f;

// A Segoe UI Symbol glyph placed inline in an Inter line, with its *ink* centred on Inter's cap
// height. Segoe UI Symbol sits its pictographs on a different vertical grid, so with plain font
// fallback a cloud or umbrella floats above the digits. The symbol is a nested text layout drawn
// through the same renderer (so it gets the line's brush), shifted vertically; the inline box
// takes Inter's ascent/descent so the line's metrics don't change.
class CenteredSymbol final : public IDWriteInlineObject {
public:
    CenteredSymbol(ComPtr<IDWriteTextLayout> glyph, float ascent, float descent, float capHeight)
        : glyph_(std::move(glyph)), ascent_(ascent), descent_(descent) {
        DWRITE_TEXT_METRICS m{};
        glyph_->GetMetrics(&m);
        width_ = m.widthIncludingTrailingWhitespace;
        // Overhangs are measured against the layout's max box, so shrink it to the text first.
        glyph_->SetMaxWidth(m.widthIncludingTrailingWhitespace);
        glyph_->SetMaxHeight(m.height);
        DWRITE_OVERHANG_METRICS o{};
        glyph_->GetOverhangMetrics(&o);
        // Ink extent relative to the nested layout's top: [-o.top, m.height + o.bottom].
        const float inkCentre = (-o.top + (m.height + o.bottom)) / 2.f;
        dy_ = (ascent_ - capHeight / 2.f) - inkCentre;   // so the ink centre lands at cap-height/2 above the baseline
        // Horizontally the box is the ink alone: Segoe UI Symbol's side bearings differ a lot from
        // glyph to glyph (a cloud nearly touched the digits while the sun stood apart), so the
        // space that follows is the same after every symbol.
        const float inkLeft = -o.left, inkRight = m.widthIncludingTrailingWhitespace + o.right;
        if (inkRight > inkLeft) {
            width_ = inkRight - inkLeft + 2.f * capHeight * kIconPad;
            dx_ = capHeight * kIconPad - inkLeft;
        }
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteInlineObject)) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --refs_; if (!r) delete this; return r; }

    HRESULT STDMETHODCALLTYPE Draw(void* ctx, IDWriteTextRenderer* renderer, FLOAT x, FLOAT y, BOOL, BOOL, IUnknown*) override {
        return glyph_->Draw(ctx, renderer, x + dx_, y + dy_);
    }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* m) override {
        *m = { width_, ascent_ + descent_, ascent_, FALSE };
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* o) override { *o = {}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before, DWRITE_BREAK_CONDITION* after) override {
        *before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }
private:
    ComPtr<IDWriteTextLayout> glyph_;
    float ascent_, descent_, width_ = 0, dx_ = 0, dy_ = 0;
    ULONG refs_ = 1;
};
// An empty inline box that reserves room, for an icon the renderer draws itself afterwards.
class Spacer final : public IDWriteInlineObject {
public:
    Spacer(float width, float ascent, float descent) : width_(width), ascent_(ascent), descent_(descent) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IDWriteInlineObject)) { *ppv = this; AddRef(); return S_OK; }
        *ppv = nullptr; return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG r = --refs_; if (!r) delete this; return r; }
    HRESULT STDMETHODCALLTYPE Draw(void*, IDWriteTextRenderer*, FLOAT, FLOAT, BOOL, BOOL, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS* m) override {
        *m = { width_, ascent_ + descent_, ascent_, FALSE };
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS* o) override { *o = {}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION* before, DWRITE_BREAK_CONDITION* after) override {
        *before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
        return S_OK;
    }
private:
    float width_, ascent_, descent_;
    ULONG refs_ = 1;
};

// Inter's equal-width digits, whose 1 has a foot: with its narrow 1 one side of 04:11 is so much shorter than the other
// that either the colon or the whole time looks off centre. "case" is the colon raised to the digits' middle, which
// the font does by itself only while no features are asked for.
constexpr wchar_t kTimeFeatures[] = L"tnum,case";

// Sunrise/sunset icon proportions, relative to s = 1.3 x the line's cap height. The horizon,
// its widest part, spans 1.2 s (plus round caps).
constexpr float kSunIconScale = 1.3f, kSunIconWidth = 1.2f;
}  // namespace

ComPtr<IDWriteTextLayout> ClockRenderer::MakeTimeLayout(const std::wstring& text, const Settings& s) {
    const std::wstring features = s.timeFeatures.empty() ? kTimeFeatures : kTimeFeatures + (L"," + s.timeFeatures);
    return MakeLayout(text, timeFamily_, DWRITE_FONT_WEIGHT_BOLD, (float)s.timeSize, (float)s.timeTracking, features);
}

// The weather line mixes Inter (text, digits, arrows) with monochrome symbols from Segoe UI
// Symbol (U+2600 and up: sun, clouds, rain, umbrella...), which Inter doesn't have.
ComPtr<IDWriteTextLayout> ClockRenderer::MakeWeatherLayout(const std::wstring& text, const Settings& s, double dips,
                                                            std::vector<FrameLayout::Icon>& icons) {
    const float size = (float)dips;
    auto layout = MakeLayout(text, dateFamily_, DWRITE_FONT_WEIGHT_MEDIUM, size, (float)s.dateTracking, s.dateFeatures);
    if (!layout) return nullptr;
    const float em = (float)dateMetrics_.designUnitsPerEm;
    const float ascent = size * dateMetrics_.ascent / em, descent = size * dateMetrics_.descent / em;
    const float capHeight = size * dateMetrics_.capHeight / em;
    ComPtr<IDWriteFontCollection> sys;
    dw_->GetSystemFontCollection(&sys);
    for (UINT32 i = 0; i < text.size();) {
        const UINT32 len = IS_HIGH_SURROGATE(text[i]) && i + 1 < text.size() ? 2 : 1;
        const UINT32 cp = len == 2 ? 0x10000 + ((text[i] - 0xD800) << 10) + (text[i + 1] - 0xDC00) : text[i];
        if (cp == kSunriseIcon || cp == kSunsetIcon) {
            ComPtr<IDWriteInlineObject> obj;
            obj.Attach(new Spacer(capHeight * (kSunIconScale * kSunIconWidth + 2.f * kIconPad), ascent, descent));
            layout->SetInlineObject(obj.Get(), { i, len });
            icons.push_back({ i, (wchar_t)cp });
        } else if (cp <= 0xFFFF && icon::IsDrawn((wchar_t)cp)) {
            ComPtr<IDWriteInlineObject> obj;
            obj.Attach(new Spacer(capHeight * (kSunIconScale * icon::Width((wchar_t)cp) + 2.f * kIconPad), ascent, descent));
            layout->SetInlineObject(obj.Get(), { i, len });
            icons.push_back({ i, (wchar_t)cp });
        } else if (cp >= 0x2600) {
            ComPtr<IDWriteTextFormat> fmt;
            ComPtr<IDWriteTextLayout> glyph;
            // Symbols run a little small next to Inter's digits.
            if (SUCCEEDED(dw_->CreateTextFormat(L"Segoe UI Symbol", sys.Get(), DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                DWRITE_FONT_STRETCH_NORMAL, size * 1.12f, L"en-us", &fmt)) &&
                SUCCEEDED(dw_->CreateTextLayout(text.c_str() + i, len, fmt.Get(), 1000.f, 1000.f, &glyph))) {
                ComPtr<IDWriteInlineObject> obj;
                obj.Attach(new CenteredSymbol(glyph, ascent, descent, capHeight));
                layout->SetInlineObject(obj.Get(), { i, len });
            }
        }
        i += len;
    }
    return layout;
}

// The sizes in a corner: a smaller clock, about as wide as the date under it. The ratios are those of the default sizes
// to 96 (time), 27 (date), 32 (gap), 29 (weather) and 27 (now playing).
static Settings CornerSizes(const Settings& s, double& mediaSize) {
    Settings c = s;
    c.timeSize = s.timeSize * 96 / 145;
    c.dateSize = s.dateSize * 27 / 32;
    c.gap = s.gap * 32 / 25;
    c.weatherSize = s.weatherSize * 29 / 28;
    mediaSize = s.weatherSize * 27 / 28;
    return c;
}

double ShadowLayer::Reach() const { return blur * 3 + std::fabs(offsetY); }

ShadowPair ShadowOf(double size, double opacity, double blur, double offsetY, double need) {
    // Tuned for the default sizes, 145 (time) and 28 to 32; sizes between them are in between.
    const double slim = std::clamp(std::log(145 / std::max(size, 1.0)) / std::log(145 / 30.0), 0.0, 1.0);
    // {big calm, big at full need, small calm, small at full need}
    auto at = [&](double b0, double b1, double s0, double s1) {
        const double b = b0 + (b1 - b0) * need, s = s0 + (s1 - s0) * need;
        return b + (s - b) * slim;
    };
    const Settings d;
    const double strong = opacity / d.shadowOpacity, soft = blur / d.shadowBlur, low = offsetY / d.shadowOffsetY;
    ShadowPair p;
    p.tight = { at(2, 2.5, 1.2, 1.6) * soft, std::min(at(0.22, 0.45, 0.32, 0.48) * strong, 1.0), 1, 0.5 * low };
    p.wide = { at(9, 10, 5, 7) * soft, std::min(at(0.22, 0.55, 0.26, 0.62) * strong, 1.0), at(1.2, 1.5, 1.6, 2.4), 1.5 * low };
    return p;
}

// Room round the text for the shadow, including the stronger one AdaptiveLegibility may add, px.
static int ShadowPad(const Settings& s, float k) {
    if (ShadowInLayers(s)) {
        double reach = 0;
        if (s.shadow)
            for (const double size : { s.timeSize, std::min(s.dateSize, s.weatherSize) }) {
                const ShadowPair p = ShadowOf(size, s.shadowOpacity, s.shadowBlur, s.shadowOffsetY, s.adaptiveLegibility ? 1 : 0);
                reach = std::max({ reach, p.wide.Reach(), p.tight.Reach() });
            }
        return (int)std::ceil((4 + reach) * k);
    }
    const double blur = std::max(s.shadow ? s.shadowBlur : 0.0, s.adaptiveLegibility ? kLegibleShadowBlur : 0.0);
    const float padDip = 4.f + (blur > 0 ? (float)(blur * 3 + std::fabs(s.shadowOffsetY)) : 0.f);
    return (int)std::ceil(padDip * k);
}

constexpr float kMediaPitch = 1.55f;   // from the line above's baseline to now playing's, in its size

bool ClockRenderer::Prepare(const Settings& given, UINT dpi, const std::wstring& date, const std::wstring& time,
                            const std::wstring& weather, FrameLayout& f, const std::wstring& media, float room) {
    f = {};
    f.place = PlaceOf(given);
    double mediaSize = given.weatherSize;
    Settings scaled;
    if (f.place.corner) scaled = CornerSizes(given, mediaSize);
    const Settings& s = f.place.corner ? scaled : given;
    f.dpi = (float)dpi;
    f.opacity = s.opacity;
    f.shadow = s.shadow;
    f.shadowOpacity = s.shadowOpacity;
    f.shadowBlur = s.shadowBlur;
    f.shadowOffsetY = s.shadowOffsetY;
    f.shadowLayers = ShadowInLayers(s);
    f.timeSize = s.timeSize;
    f.lineSize = std::min(s.dateSize, s.weatherSize);
    f.secondaryAlpha = (float)(s.secondaryOpacity / 100.0);
    f.timeText = time;
    f.dateText = date;
    f.weatherText = weather;
    f.mediaText = media;
    ClockGeometry& g = f.g;
    const float k = f.dpi / 96.f;   // DIP -> px

    f.time = MakeTimeLayout(time, s);
    f.date = MakeLayout(date, dateFamily_, DWRITE_FONT_WEIGHT_MEDIUM, (float)s.dateSize, (float)s.dateTracking, s.dateFeatures);
    if (!f.time || !f.date) return false;
    std::wstring zeros = time;   // same characters, every digit as Inter's widest
    for (auto& ch : zeros) if (ch >= L'0' && ch <= L'9') ch = L'0';
    const auto ref = MakeTimeLayout(zeros, s);
    DWRITE_TEXT_METRICS zm{};
    if (ref && SUCCEEDED(ref->GetMetrics(&zm))) f.timeRefWidth = f.hhmmWidth = zm.width;
    // 9:05 or 12:05 PM: the weather line has the same room at every hour, with or without AM/PM.
    if (!weather.empty() && zeros != L"00:00")
        if (const auto hhmm = MakeTimeLayout(L"00:00", s); hhmm && SUCCEEDED(hhmm->GetMetrics(&zm))) f.hhmmWidth = zm.width;
    f.weatherBudget = f.hhmmWidth * (float)(s.weatherMaxWidth / 100.0);
    if (room > 0) f.weatherBudget = std::min(f.weatherBudget, room);
    if (!f.weatherText.empty()) f.weather = MakeWeatherLayout(f.weatherText, s, s.weatherSize, f.weatherIcons);
    // Long titles end in "...". (Never narrower than the time: with no room for that either, nothing fits.) In a corner
    // the time is smaller but the title is not, so there it may be as long as under the large time.
    float budget = (f.timeRefWidth > 0 ? f.timeRefWidth : 300.f) * (float)(s.nowPlayingMaxWidth / 100.0 * given.timeSize / s.timeSize);
    if (room > 0) budget = std::min(budget, std::max(room, f.timeRefWidth));
    if (!media.empty() && (f.media = MakeWeatherLayout(media, s, mediaSize, f.mediaIcons))) {
        f.media->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        f.media->SetMaxWidth(budget);
        ComPtr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(dw_->CreateEllipsisTrimmingSign(f.media.Get(), &ellipsis))) {
            const DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            f.media->SetTrimming(&trim, ellipsis.Get());
        }
    }

    {
        wchar_t sk[256];
        // (the budget too: the screen's width can limit it, so a long title can end elsewhere on another monitor)
        swprintf_s(sk, L"%u|%g|%g|%g|%g|%g|%g|%g|%g|%g|", dpi, s.timeSize, s.timeTracking, s.dateSize, s.dateTracking,
                   s.weatherSize, mediaSize, s.weatherMaxWidth, f.timeRefWidth, budget);
        f.styleKey = sk + s.timeFeatures + L"|" + s.dateFeatures;
    }
    if (f.place.corner) {
        f.timeStillText = zeros;
        if (!time.empty()) f.timeStillText[0] = time[0];
        f.timeStill = MakeTimeLayout(f.timeStillText, s);
        if (!f.timeStill) return false;
        PlaceInCorner(s, mediaSize, f);
        return true;
    }

    DWRITE_TEXT_METRICS tm{}, dm{}, wm{}, mm{};
    f.time->GetMetrics(&tm);
    f.date->GetMetrics(&dm);
    DWRITE_LINE_METRICS tl{}, dl{}, wl{}, ml{}; UINT32 n;
    f.time->GetLineMetrics(&tl, 1, &n);
    f.date->GetLineMetrics(&dl, 1, &n);
    if (f.weather) {
        f.weather->GetMetrics(&wm);
        f.weather->GetLineMetrics(&wl, 1, &n);
        f.weatherBaseline = wl.baseline;
        f.weatherWidth = wm.width;
        f.weatherCap = (float)s.weatherSize * dateMetrics_.capHeight / dateMetrics_.designUnitsPerEm;
    }
    if (f.media) {
        f.media->GetMetrics(&mm);
        f.media->GetLineMetrics(&ml, 1, &n);
        f.mediaBaseline = ml.baseline;
        f.mediaCap = (float)s.weatherSize * dateMetrics_.capHeight / dateMetrics_.designUnitsPerEm;
    }

    // Block geometry in DIPs, y = 0 at the top of the date's capitals. The weather line hangs
    // below the time and doesn't count toward the block's centre (anchorY), so turning it on or off
    // doesn't move the date and time. Position=centre goes by the middle of what is there (middleY).
    const float capRatio = (float)dateMetrics_.capHeight / dateMetrics_.designUnitsPerEm;
    const float dateCap = (float)s.dateSize * capRatio;
    const float timeCap = (float)s.timeSize * timeMetrics_.capHeight / timeMetrics_.designUnitsPerEm;
    const float dateBase = dateCap;
    const float timeBase = dateCap + (float)s.gap + timeCap;
    const float weatherBase = timeBase + (float)s.weatherGap + (float)s.weatherSize * capRatio;
    const float dateTop = dateBase - dl.baseline, dateBottom = dateTop + dm.height;
    const float timeTop = timeBase - tl.baseline, timeBottom = timeTop + tm.height;
    const float weatherBottom = f.weather ? weatherBase - wl.baseline + wm.height : timeBottom;
    // The now-playing line hangs under the weather line (or takes its place when there is none).
    const float mediaBase = f.weather ? weatherBase + (float)s.weatherSize * kMediaPitch : weatherBase;
    const float mediaBottom = f.media ? mediaBase - ml.baseline + mm.height : timeBottom;
    const float contentTop = std::min(dateTop, timeTop);
    const float contentBottom = std::max({ dateBottom, timeBottom, weatherBottom, mediaBottom });
    // The time is placed by its colon: the eye takes that as the middle, and the digits' equal widths keep the two
    // ends even. The colon of HH:MM, its middle character, is on the centre line. Any other time (7:05, 7:05 PM) has
    // it where it is when that time is all zeros and its ink is centred, so it doesn't move with the digits there either.
    float timeShift = 0;   // DIPs the time sits right of advance-box centring
    float boxShift = 0;    // the same for its ink box alone
    {
        Ink ink;
        if (TimeInk(f.time.Get(), time, s, ink)) {
            boxShift = tm.width / 2.f - (ink.left + ink.right) / 2.f;
            timeShift = boxShift;
        }
    }
    const size_t colon = time.find(L':');
    if (colon != std::wstring::npos && colon < 32) {
        // The colon's middle, DIPs from the layout's left edge. Its cell includes the tracking after it (MakeLayout);
        // the glyph sits in the rest. CentreLines trues it up from the drawn colon.
        const float trail = colon + 1 < time.size() ? (float)(s.timeSize * s.timeTracking / 100.0) : 0.f;
        auto colonIn = [&](IDWriteTextLayout* layout, float& x) {
            DWRITE_HIT_TEST_METRICS hm{};
            FLOAT hx = 0, hy = 0;
            if (FAILED(layout->HitTestTextPosition((UINT32)colon, FALSE, &hx, &hy, &hm))) return false;
            x = hm.left + (hm.width - trail) / 2.f;
            return true;
        };
        float x = 0, zeroX = 0;
        Ink zero;
        if (colonIn(f.time.Get(), x)) {
            const bool inMiddle = colon * 2 + 1 == time.size();
            if (!inMiddle && ref && colonIn(ref.Get(), zeroX) && TimeInk(ref.Get(), zeros, s, zero))
                f.colonAt = zeroX - (zero.left + zero.right) / 2.f;
            timeShift = tm.width / 2.f - x + f.colonAt;
            f.colonIndex = (int)colon;
        }
    }
    const float contentW = std::max({ dm.width, tm.width + 2.f * std::fabs(timeShift),
                                      f.weather ? wm.width : 0.f, f.media ? mm.width : 0.f });

    const int pad = ShadowPad(s, k);
    g.width = (int)std::ceil((contentW + 2.f * kLineSlackDip) * k) + 2 * pad;
    g.width += g.width & 1;
    g.height = (int)std::ceil((contentBottom - contentTop) * k) + 2 * pad;
    g.anchorX = g.width / 2;
    g.lines = { pad, pad, g.width - pad, g.height - pad };

    // Baselines on whole pixels for consistent stems.
    const float dateBasePx = pad + std::round((dateBase - contentTop) * k);
    const float timeBasePx = pad + std::round((timeBase - contentTop) * k);
    const float lastBasePx = f.media ? pad + std::round((mediaBase - contentTop) * k)
                           : f.weather ? pad + std::round((weatherBase - contentTop) * k) : timeBasePx;
    g.anchorY = (int)std::lround(((dateBasePx - dateCap * k) + timeBasePx) / 2.f);
    g.middleY = (int)std::lround(((dateBasePx - dateCap * k) + lastBasePx) / 2.f);
    // The wallpaper is sampled over the date+time block at a width that doesn't depend on the
    // digits (the time with every digit as "0"), so "6:38" vs "06:38" or a narrow "11:11" can't
    // tip a wallpaper sitting near BrightThreshold from light to dark text.
    // Placed by its colon the time's ink can sit a little off the centre line: the band follows it, so the text colour is chosen from the wallpaper actually behind the digits.
    const float timeOff = timeShift - boxShift, timeW = f.timeRefWidth > 0 ? f.timeRefWidth : tm.width;
    const float inkL = std::min(-dm.width / 2.f, timeOff - timeW / 2.f), inkR = std::max(dm.width / 2.f, timeOff + timeW / 2.f);
    g.ink = { (LONG)(g.anchorX + inkL * k), (LONG)(dateBasePx - dateCap * k),
              (LONG)(g.anchorX + inkR * k), (LONG)timeBasePx };

    // Each line starts on a whole pixel. Glyphs are positioned with sub-pixel precision, so this
    // keeps an unchanged run of characters (e.g. "04:1" in 04:16 -> 04:17) at the same sub-pixel
    // phase from one minute to the next: a transition slides it by whole pixels and it lands
    // identical to the next static frame.
    const float cx = g.anchorX / k;
    auto snap = [k](float dip) { return std::round(dip * k) / k; };
    f.dateOrigin = { snap(cx - dm.width / 2.f), dateBasePx / k - dl.baseline };
    f.timeOrigin = { snap(cx - tm.width / 2.f + timeShift), timeBasePx / k - tl.baseline };
    if (f.weather) {
        const float weatherBasePx = pad + std::round((weatherBase - contentTop) * k);
        f.weatherOrigin = { snap(cx - wm.width / 2.f), weatherBasePx / k - wl.baseline };
    }
    if (f.media) {
        const float mediaBasePx = pad + std::round((mediaBase - contentTop) * k);
        f.mediaOrigin = { snap(cx - mm.width / 2.f), mediaBasePx / k - ml.baseline };
    }
    return true;
}

bool ClockRenderer::TimeInk(IDWriteTextLayout* layout, const std::wstring& text, const Settings& s, Ink& ink) {
    const std::wstring key = text + L"|" + std::to_wstring(s.timeSize) + L"|" + std::to_wstring(s.timeTracking) + L"|" + s.timeFeatures;
    auto it = std::find_if(inkCache_.begin(), inkCache_.end(), [&](const auto& e) { return e.first == key; });
    if (it != inkCache_.end()) { ink = it->second; return true; }
    if (!MeasureInk(layout, ink)) return false;
    if (inkCache_.size() >= 8) inkCache_.erase(inkCache_.begin());
    inkCache_.emplace_back(key, ink);
    return true;
}

// The time, then under it the date, the weather and what is playing, all from the same edge. The time's place depends on
// nothing that comes and goes: at the bottom, a line keeps its room while it is switched on.
void ClockRenderer::PlaceInCorner(const Settings& s, double mediaSize, FrameLayout& f) {
    ClockGeometry& g = f.g;
    const float k = f.dpi / 96.f;
    const bool right = f.place.right;
    struct Metrics { float width = 0, height = 0, baseline = 0; };
    auto measure = [](IDWriteTextLayout* layout) {
        Metrics m;
        DWRITE_TEXT_METRICS tm{};
        DWRITE_LINE_METRICS lm{};
        UINT32 n = 0;
        if (!layout) return m;
        layout->GetMetrics(&tm);
        layout->GetLineMetrics(&lm, 1, &n);
        return Metrics{ tm.width, tm.height, lm.baseline };
    };
    const Metrics time = measure(f.time.Get()), date = measure(f.date.Get()), weather = measure(f.weather.Get()),
                  media = measure(f.media.Get());
    const float capRatio = (float)dateMetrics_.capHeight / dateMetrics_.designUnitsPerEm;
    const float timeCap = (float)s.timeSize * timeMetrics_.capHeight / timeMetrics_.designUnitsPerEm;
    f.weatherWidth = weather.width;
    f.weatherBaseline = weather.baseline;
    f.weatherCap = (float)s.weatherSize * capRatio;
    f.mediaBaseline = media.baseline;
    f.mediaCap = (float)mediaSize * capRatio;

    // Baselines in DIPs, y = 0 at the digits' top.
    const float timeBase = timeCap, dateBase = timeBase + (float)s.gap + (float)s.dateSize * capRatio;
    // The first line under the date: as far from it as the date is from the time (a small Gap doesn't push them together).
    auto underDate = [&](float size, float cap) { return dateBase + std::max((float)s.gap + cap, size * kMediaPitch); };
    const float weatherBase = underDate((float)s.weatherSize, f.weatherCap);
    auto mediaUnder = [&](bool weatherLine) {
        return weatherLine ? weatherBase + (float)mediaSize * kMediaPitch : underDate((float)mediaSize, f.mediaCap);
    };
    const float mediaBase = mediaUnder(f.weather != nullptr);
    const bool weatherRoom = f.weather || (s.showWeather && !s.weatherCity.empty());
    const float lastBase = s.nowPlaying ? mediaUnder(weatherRoom) : weatherRoom ? weatherBase : dateBase;
    float top = timeBase - time.baseline, bottom = top + time.height;
    auto include = [&](const Metrics& m, float base) {
        if (m.height <= 0) return;
        top = std::min(top, base - m.baseline);
        bottom = std::max(bottom, base - m.baseline + m.height);
    };
    include(date, dateBase);
    include(weather, weatherBase);
    include(media, mediaBase);
    const float contentW = std::max({ time.width, date.width, weather.width, media.width });

    const int pad = ShadowPad(s, k), slack = (int)std::ceil(kLineSlackDip * k);
    g.width = (int)std::ceil(contentW * k) + 2 * (slack + pad);
    g.height = (int)std::ceil((bottom - top) * k) + 2 * pad;
    g.anchorX = right ? g.width - pad - slack : pad + slack;
    g.lines = { pad, pad, g.width - pad, g.height - pad };
    auto row = [&](float base) { return pad + std::round((base - top) * k); };   // a baseline, on a whole pixel
    const float timePx = row(timeBase), datePx = row(dateBase), weatherPx = row(weatherBase), mediaPx = row(mediaBase);
    const float digitsPx = timePx - std::round(timeCap * k);
    g.anchorY = g.middleY = (int)(!f.place.bottom ? digitsPx : row(lastBase));
    // With the room kept for a line that isn't there: else the screensaver's drift would turn back elsewhere as it goes.
    if (f.place.bottom) g.lines.bottom = g.anchorY + (LONG)std::ceil((date.height - date.baseline) * k);
    // The wallpaper is sampled behind the time and the date, whatever the digits (as in the centred layout).
    const LONG wide = (LONG)(std::max(date.width, f.timeRefWidth > 0 ? f.timeRefWidth : time.width) * k);
    g.ink = { right ? g.anchorX - wide : g.anchorX, (LONG)digitsPx, right ? g.anchorX : g.anchorX + wide, (LONG)datePx };

    // Every line starts on a whole pixel, as in the centred layout. The digits are equally wide but not their ink, so the
    // time is placed by one that has its first digit and then zeros: nothing moves from minute to minute,
    // and on the left a 1 in front still stands on the edge. On the right a time can end up to 3 DIP before it.
    auto snap = [k](float dip) { return std::round(dip * k) / k; };
    const float edge = g.anchorX / k;
    Ink ink;
    if (!TimeInk(f.timeStill.Get(), f.timeStillText, s, ink)) ink = { 0, time.width };
    f.timeOrigin = { snap(edge - (right ? ink.right : ink.left)), timePx / k - time.baseline };
    auto start = [&](float width) { return snap(right ? edge - width : edge); };
    f.dateOrigin = { start(date.width), datePx / k - date.baseline };
    f.weatherOrigin = { start(weather.width), weatherPx / k - weather.baseline };
    f.mediaOrigin = { start(media.width), mediaPx / k - media.baseline };
}

float ClockRenderer::TimeCharX(const FrameLayout& f, UINT32 index) {
    FLOAT x = 0, y = 0;
    DWRITE_HIT_TEST_METRICS m{};
    f.time->HitTestTextPosition(index, FALSE, &x, &y, &m);
    return (f.timeOrigin.x + x) * f.dpi / 96.f;
}

bool ClockRenderer::TimeBox(const FrameLayout& f, UINT32 from, UINT32 to, RECT& box) {
    DWRITE_LINE_METRICS line{};
    UINT32 lines = 0;
    DWRITE_HIT_TEST_METRICS m{};
    FLOAT x = 0, y = 0;
    FLOAT size = 0;
    if (from >= to || FAILED(f.time->GetLineMetrics(&line, 1, &lines)) || !lines || FAILED(f.time->GetFontSize(0, &size)) ||
        FAILED(f.time->HitTestTextPosition(to - 1, FALSE, &x, &y, &m)))
        return false;
    const float k = f.dpi / 96.f, base = f.timeOrigin.y + line.baseline;
    const float cap = size * timeMetrics_.capHeight / timeMetrics_.designUnitsPerEm;
    box = { (LONG)std::floor(TimeCharX(f, from)), std::lround((base - cap) * k),
            (LONG)std::ceil((f.timeOrigin.x + x + m.width) * k), std::lround(base * k) };
    return box.right > box.left && box.bottom > box.top;
}

float ClockRenderer::WeatherCharX(const FrameLayout& f, UINT32 index) {
    FLOAT x = 0, y = 0;
    DWRITE_HIT_TEST_METRICS m{};
    const UINT32 len = (UINT32)f.weatherText.size();
    if (index < len) f.weather->HitTestTextPosition(index, FALSE, &x, &y, &m);
    else if (len) f.weather->HitTestTextPosition(len - 1, TRUE, &x, &y, &m);
    return (f.weatherOrigin.x + x) * f.dpi / 96.f;
}

bool ClockRenderer::LineBox(const FrameLayout& f, Line line, UINT32 from, UINT32 to, bool digits, RECT& box) {
    IDWriteTextLayout* const layout = line == kDateLine ? f.date.Get() : line == kWeatherLine ? f.weather.Get() : f.media.Get();
    const D2D1_POINT_2F origin = line == kDateLine ? f.dateOrigin : line == kWeatherLine ? f.weatherOrigin : f.mediaOrigin;
    DWRITE_LINE_METRICS lm{};
    UINT32 lines = 0;
    DWRITE_TEXT_METRICS tm{};
    FLOAT size = 0;
    if (!layout || FAILED(layout->GetLineMetrics(&lm, 1, &lines)) || !lines || FAILED(layout->GetMetrics(&tm)) || FAILED(layout->GetFontSize(0, &size)))
        return false;
    const float k = f.dpi / 96.f, base = origin.y + lm.baseline, cap = size * dateMetrics_.capHeight / dateMetrics_.designUnitsPerEm;
    // (over the capitals: b, d, f, and the icons; under the baseline: g, y, the comma)
    const float over = digits ? cap : cap * 1.12f, under = digits ? 0.f : cap * 0.32f;
    float left = (origin.x + tm.left) * k, right = (origin.x + tm.left + tm.width) * k;
    if (line == kWeatherLine) { left = WeatherCharX(f, from); right = WeatherCharX(f, to); }
    box = { (LONG)std::floor(left), std::lround((base - over) * k), std::max((LONG)std::ceil(right), (LONG)std::floor(left) + 1),
            std::lround((base + under) * k) };
    return box.bottom > box.top;
}

RECT ClockRenderer::WithShadow(const FrameLayout& f, RECT box) const {
    const bool shadow = f.shadow && f.shadowOpacity > 0;
    const LONG ink = (box.bottom - box.top) / 10 + 2;
    double reach = 3 * f.shadowBlur + std::fabs(f.shadowOffsetY);
    if (f.shadowLayers) {
        const ShadowPair p = ShadowOf(f.timeSize, f.shadowOpacity, f.shadowBlur, f.shadowOffsetY, f.legibility);
        reach = std::max(p.wide.Reach(), p.tight.Reach());
    }
    const LONG m = ink + (shadow ? (LONG)std::ceil(reach * f.dpi / 96.0) : 0);
    InflateRect(&box, m, m);
    const RECT all{ 0, 0, f.g.width, f.g.height };
    IntersectRect(&box, &box, &all);
    // From a whole DIP on, both ways (every 5 px at 125%): Direct2D rounds the text's place in DIPs, so from any other
    // pixel the part would stand up to half a pixel off its place in the whole frame, and jump there as it stops rolling.
    const LONG step = (LONG)(f.dpi / std::gcd((UINT)f.dpi, 96u));
    box.left -= box.left % step;
    box.top -= box.top % step;
    return box;
}

bool ClockRenderer::CreateDevices() {
    // WARP (software) D3D device: the clock redraws once a minute, so there is no GPU memory
    // to hold and no device-lost handling (driver updates, GPU resets) to worry about.
    ComPtr<ID3D11Device> d3d;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   nullptr, 0, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
    if (FAILED(hr)) { Log(L"D3D11CreateDevice(WARP) failed 0x%08X", hr); return false; }
    ComPtr<IDXGIDevice> dxgi;
    if (FAILED(d3d.As(&dxgi))) return false;
    if (FAILED(d2d_->CreateDevice(dxgi.Get(), &d2dDevice_))) return false;
    if (FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &offDc_))) return false;
    hr = DCompositionCreateDevice2(d2dDevice_.Get(), IID_PPV_ARGS(&dcomp_));
    if (FAILED(hr)) { Log(L"DCompositionCreateDevice2 failed 0x%08X", hr); return false; }
    return true;
}

void ClockRenderer::CommitFailed(HRESULT hr) {
    Log(L"Commit failed 0x%08X", hr);
    // A composition device that has gone bad stays bad: every later Commit fails and the clock
    // freezes. Note it so the app can drop it and build everything again (ResetDevices).
    BOOL valid = TRUE;
    if (!lost_ && dcomp_ && SUCCEEDED(dcomp_->CheckDeviceState(&valid)) && !valid) {
        lost_ = true;
        Log(L"composition device lost");
    }
}

void ClockRenderer::ResetDevices() {
    targets_.clear();            // (the weather effects and transitions live in these)
    previewCache_ = PreviewCache();
    dcomp_.Reset();
    offDc_.Reset();
    d2dDevice_.Reset();
    lost_ = false;               // the next draw creates fresh devices
}

void ClockRenderer::ReleaseTarget(HWND hwnd) {
    const size_t n = targets_.size();
    std::erase_if(targets_, [hwnd](const auto& t) { return !hwnd || t->hwnd == hwnd; });
    if (dcomp_ && targets_.size() != n) dcomp_->Commit();
}

namespace {
// Blurs a w x h picture with a Gaussian of `sigma` px; outside it is 0. `t`: a second buffer of the same size.
void Blur(std::vector<float>& a, std::vector<float>& t, int w, int h, float sigma) {
    if (sigma < 0.2f) return;
    std::vector<float> line, sum((size_t)w);
    if (sigma < 3) {   // the curve itself, across and then down
        const int r = (int)std::ceil(3 * sigma);
        std::vector<float> k((size_t)r + 1);
        float all = 0;
        for (int i = 0; i <= r; ++i) { k[i] = std::exp(-(float)(i * i) / (2 * sigma * sigma)); all += i ? 2 * k[i] : k[i]; }
        for (float& v : k) v /= all;
        line.assign((size_t)w + 2 * r, 0.f);
        for (int y = 0; y < h; ++y) {
            const float* const from = a.data() + (size_t)y * w;
            float* const to = t.data() + (size_t)y * w;
            std::copy(from, from + w, line.begin() + r);
            const float* const mid = line.data() + r;
            for (int x = 0; x < w; ++x) to[x] = mid[x] * k[0];
            for (int i = 1; i <= r; ++i) for (int x = 0; x < w; ++x) to[x] += (mid[x - i] + mid[x + i]) * k[i];
        }
        for (int y = 0; y < h; ++y) {
            float* const to = a.data() + (size_t)y * w;
            std::fill(to, to + w, 0.f);
            for (int i = std::max(-r, -y); i <= std::min(r, h - 1 - y); ++i) {
                const float* const from = t.data() + (size_t)(y + i) * w;
                const float v = k[std::abs(i)];
                for (int x = 0; x < w; ++x) to[x] += from[x] * v;
            }
        }
        return;
    }
    // Three running averages, each way, come within 1% of the curve and cost the same however wide it is. Their widths
    // are odd, and differ by 2 where that gets nearer to `sigma`.
    const double ideal = std::sqrt(4.0 * sigma * sigma + 1);
    int low = (int)ideal;
    if (low % 2 == 0) --low;
    const int lows = (int)std::lround((12.0 * sigma * sigma - 3.0 * low * low - 12.0 * low - 9) / (-4.0 * low - 4));
    for (int pass = 0; pass < 3; ++pass) {
        const int r = (pass < lows ? low : low + 2) / 2;
        const float share = 1.f / (float)(2 * r + 1);
        line.assign((size_t)w + 2 * r + 1, 0.f);
        for (int y = 0; y < h; ++y) {
            const float* const from = a.data() + (size_t)y * w;
            float* const to = t.data() + (size_t)y * w;
            std::copy(from, from + w, line.begin() + r + 1);   // line[x] leaves as line[x + 2r + 1] comes in
            double run = 0;
            for (int x = 0; x < std::min(r, w); ++x) run += from[x];
            for (int x = 0; x < w; ++x) {
                run += (x + r < w ? from[x + r] : 0.f) - line[x];
                to[x] = (float)run * share;
            }
        }
        std::fill(sum.begin(), sum.end(), 0.f);
        for (int y = -r; y < h; ++y) {
            if (y + r < h) { const float* const in = t.data() + (size_t)(y + r) * w; for (int x = 0; x < w; ++x) sum[x] += in[x]; }
            if (y - r - 1 >= 0) { const float* const out = t.data() + (size_t)(y - r - 1) * w; for (int x = 0; x < w; ++x) sum[x] -= out[x]; }
            if (y < 0) continue;
            float* const to = a.data() + (size_t)y * w;
            for (int x = 0; x < w; ++x) to[x] = sum[x] * share;
        }
    }
}

// Lays the shadow of what is drawn in `text` (premultiplied BGRA, W x H) over `shade` (opacity 0..1): these layers.
void AddShadow(std::vector<float>& shade, const std::vector<BYTE>& text, int W, int H, std::initializer_list<ShadowLayer> layers, float px) {
    auto ink = [&](int x, int y) { return text[((size_t)y * W + x) * 4 + 3]; };
    int left = W, top = H, right = -1, bottom = -1;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (ink(x, y)) { left = std::min(left, x); right = std::max(right, x); top = std::min(top, y); bottom = y; }
    if (right < 0) return;
    std::vector<float> a, t;
    for (const ShadowLayer& layer : layers) {
        if (layer.opacity <= 0) continue;
        // Only as far as it reaches: most of a frame has no text near.
        const float sigma = (float)layer.blur * px, down = (float)layer.offsetY * px;
        const int reach = (int)std::ceil(3 * sigma) + 2;
        const int x0 = std::max(0, left - reach), x1 = std::min(W, right + reach + 1), y0 = std::max(0, top - reach), y1 = std::min(H, bottom + reach + 1);
        const int w = x1 - x0, h = y1 - y0;
        a.assign((size_t)w * h, 0.f);
        t.resize(a.size());
        for (int y = top; y <= bottom; ++y)
            for (int x = left; x <= right; ++x) a[(size_t)(y - y0) * w + (x - x0)] = (float)ink(x, y) / 255.f;
        Blur(a, t, w, h, sigma);
        const int whole = (int)std::floor(down);
        const float part = down - (float)whole, gain = (float)layer.gain, opacity = (float)layer.opacity;
        for (int y = 0; y < h; ++y) {
            const int at = y0 + y + whole;   // this row lands here, `part` of it on the next one
            if (at < 0 || at >= H) continue;
            const float* const here = a.data() + (size_t)y * w;
            const float* const above = y ? here - w : here;
            float* const to = shade.data() + (size_t)at * W + x0;
            for (int x = 0; x < w; ++x) {
                const float v = std::min((here[x] * (1 - part) + above[x] * part) * gain, 1.f) * opacity;
                to[x] += v * (1 - to[x]);
            }
        }
    }
}
}  // namespace

ComPtr<ID2D1Bitmap1> ClockRenderer::RenderFrame(const FrameLayout& f, COLORREF color, bool darkText,
                                               bool drawDate, UINT32 timeMask, bool drawWeather, bool drawMedia,
                                               const RECT* part, UINT32 weatherFrom, UINT32 weatherTo) {
    const int W = part ? part->right - part->left : f.g.width, H = part ? part->bottom - part->top : f.g.height;
    if (W <= 0 || H <= 0) return nullptr;
    if (!dcomp_ && !CreateDevices()) return nullptr;

    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), f.dpi, f.dpi);
    // A shadow in layers is sized to the text, so the time and the other lines are drawn apart.
    const bool shadow = f.shadow && f.shadowOpacity > 0, layers = shadow && f.shadowLayers;
    const bool lines = drawDate || drawWeather || drawMedia, apart = layers && timeMask && lines;
    ComPtr<ID2D1Bitmap1> textBmp, linesBmp, frame;
    if (apart && FAILED(offDc_->CreateBitmap(D2D1::SizeU(W, H), nullptr, 0, bp, &linesBmp))) return nullptr;
    if (FAILED(offDc_->CreateBitmap(D2D1::SizeU(W, H), nullptr, 0, bp, &textBmp))) return nullptr;

    offDc_->SetDpi(f.dpi, f.dpi);
    offDc_->SetTransform(D2D1::Matrix3x2F::Identity());
    offDc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    // Hidden time characters keep their layout position but draw with a transparent brush.
    const UINT32 len = (UINT32)f.timeText.size();
    const UINT32 all = len >= 32 ? ~0u : (1u << len) - 1;
    const bool masked = (timeMask & all) != all;
    const UINT32 weatherLen = (UINT32)f.weatherText.size();
    weatherTo = std::min(weatherTo, weatherLen);
    const bool cut = drawWeather && f.weather && (weatherFrom > 0 || weatherTo < weatherLen);
    ComPtr<ID2D1SolidColorBrush> brush, clear;
    if (FAILED(offDc_->CreateSolidColorBrush(ToColor(color, (float)(f.opacity / 100.0)), &brush))) return nullptr;
    if ((masked || cut) && FAILED(offDc_->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0), &clear))) return nullptr;
    if (masked)
        for (UINT32 i = 0; i < len && i < 32; ++i)
            if (!(timeMask & (1u << i))) f.time->SetDrawingEffect(clear.Get(), { i, 1 });
    if (cut) {
        if (weatherFrom > 0) f.weather->SetDrawingEffect(clear.Get(), { 0, weatherFrom });
        if (weatherTo < weatherLen) f.weather->SetDrawingEffect(clear.Get(), { weatherTo, weatherLen - weatherTo });
    }

    // 1) The text, in a bitmap of its own.
    offDc_->SetTarget(textBmp.Get());
    if (part) offDc_->SetTransform(D2D1::Matrix3x2F::Translation(-part->left * 96.f / f.dpi, -part->top * 96.f / f.dpi));
    offDc_->BeginDraw();
    offDc_->Clear(D2D1::ColorF(0, 0, 0, 0));
    if (timeMask) offDc_->DrawTextLayout(f.timeOrigin, f.time.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
    if (apart) {
        offDc_->SetTarget(linesBmp.Get());
        offDc_->Clear(D2D1::ColorF(0, 0, 0, 0));
    }
    if (drawDate) offDc_->DrawTextLayout(f.dateOrigin, f.date.Get(), brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
    bool drawn = true;   // false: a line is missing, so the frame isn't used
    // A line in the date's font with drawn icons (the weather and now-playing lines).
    auto drawLine = [&](IDWriteTextLayout* layout, D2D1_POINT_2F origin, float baseline, float cap,
                        const std::vector<FrameLayout::Icon>& icons, float alpha, UINT32 first, UINT32 last) {
        ComPtr<ID2D1SolidColorBrush> lineBrush = brush;
        if (alpha < 1.f && FAILED(offDc_->CreateSolidColorBrush(ToColor(color, (float)(f.opacity / 100.0) * alpha), &lineBrush))) { drawn = false; return; }
        offDc_->DrawTextLayout(origin, layout, lineBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
        if (icons.empty()) return;
        // Strokes overlap where they join, so they are drawn opaque into a layer that carries
        // the text's opacity (a translucent brush would darken every joint).
        ComPtr<ID2D1SolidColorBrush> solid;
        if (FAILED(offDc_->CreateSolidColorBrush(ToColor(color, 1.f), &solid))) { drawn = false; return; }
        offDc_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                 D2D1::IdentityMatrix(), (float)(f.opacity / 100.0) * alpha), nullptr);
        for (const auto& icon : icons) {
            if (icon.pos < first || icon.pos >= last) continue;
            FLOAT x = 0, y = 0;
            DWRITE_HIT_TEST_METRICS m{};
            layout->HitTestTextPosition(icon.pos, FALSE, &x, &y, &m);
            if (m.width <= 0) continue;   // trimmed away by the ellipsis
            const float ix = origin.x + m.left, base = origin.y + baseline;
            if (icon.kind == kSunriseIcon || icon.kind == kSunsetIcon)
                DrawSunIcon(solid.Get(), ix, base, cap, icon.kind == kSunriseIcon, f.dpi);
            else
                DrawWeatherIcon(solid.Get(), ix, base, cap, icon.kind);
        }
        offDc_->PopLayer();
    };
    if (drawWeather && f.weather)
        drawLine(f.weather.Get(), f.weatherOrigin, f.weatherBaseline, f.weatherCap, f.weatherIcons, f.secondaryAlpha, weatherFrom, weatherTo);
    if (drawMedia && f.media)
        drawLine(f.media.Get(), f.mediaOrigin, f.mediaBaseline, f.mediaCap, f.mediaIcons, f.mediaAlpha * f.secondaryAlpha, 0, ~0u);
    if (f.guide) {   // self-test: the centre line
        ComPtr<ID2D1SolidColorBrush> red;
        const float x = f.g.anchorX * 96.f / f.dpi;   // the boundary between the two middle pixel columns
        if (SUCCEEDED(offDc_->CreateSolidColorBrush(D2D1::ColorF(1.f, 0.25f, 0.25f, 0.9f), &red))) offDc_->DrawLine({ x, 0 }, { x, H * 96.f / f.dpi }, red.Get(), 2.f * 96.f / f.dpi);
    }
    HRESULT hr = offDc_->EndDraw();
    if (SUCCEEDED(hr) && !drawn) hr = E_OUTOFMEMORY;
    if (masked) f.time->SetDrawingEffect(nullptr, { 0, len });
    if (cut) f.weather->SetDrawingEffect(nullptr, { 0, weatherLen });
    offDc_->SetTransform(D2D1::Matrix3x2F::Identity());

    offDc_->SetTarget(nullptr);
    if (SUCCEEDED(hr) && !shadow) return textBmp;

    // 2) Its shadow, under it. Blurred here and not by Direct2D's effects: on the software device those cost over ten
    // times as much, and their shaders and buffers stay in memory.
    std::vector<BYTE> px, over;
    if (SUCCEEDED(hr) && (!ReadFrame(textBmp.Get(), px) || (apart && !ReadFrame(linesBmp.Get(), over)))) hr = E_FAIL;
    if (SUCCEEDED(hr)) {
        std::vector<float> shade((size_t)W * H, 0.f);
        const float k = f.dpi / 96.f;
        if (layers) {
            const ShadowPair big = ShadowOf(f.timeSize, f.shadowOpacity, f.shadowBlur, f.shadowOffsetY, f.legibility);
            const ShadowPair fine = ShadowOf(f.lineSize, f.shadowOpacity, f.shadowBlur, f.shadowOffsetY, f.legibility);
            const ShadowPair& first = timeMask ? big : fine;
            AddShadow(shade, px, W, H, { first.wide, first.tight }, k);
            if (apart) AddShadow(shade, over, W, H, { fine.wide, fine.tight }, k);
        } else {
            AddShadow(shade, px, W, H, { { f.shadowBlur, f.shadowOpacity / 100.0, 1, f.shadowOffsetY } }, k);
        }
        // Dark under light text; a fainter light halo under dark text.
        const float strength = !darkText ? 1.f : layers ? 0.8f : 0.6f, tone = darkText ? 1.f : 0.f;
        for (size_t i = 0; i < shade.size(); ++i) {
            BYTE* const p = &px[i * 4];
            const BYTE* const o = apart ? &over[i * 4] : nullptr;
            if (!o && shade[i] <= 0) continue;
            const float keep = o ? 1 - (float)o[3] / 255.f : 1.f;
            const float under = shade[i] * strength * (1 - (float)p[3] / 255.f);
            for (int c = 0; c < 4; ++c) {
                const float v = ((float)p[c] + under * (c == 3 ? 255.f : tone * 255.f)) * keep + (o ? (float)o[c] : 0.f);
                p[c] = (BYTE)std::min(v + 0.5f, 255.f);
            }
        }
        hr = offDc_->CreateBitmap(D2D1::SizeU(W, H), px.data(), (UINT32)W * 4, bp, &frame);
    }
    if (FAILED(hr)) { Log(L"frame draw failed 0x%08X", hr); return nullptr; }
    return frame;
}

bool ClockRenderer::ReadFrame(ID2D1Bitmap1* bmp, std::vector<BYTE>& px) {
    if (!bmp || !offDc_) return false;
    const D2D1_SIZE_U sz = bmp->GetPixelSize();
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, bmp->GetPixelFormat());
    ComPtr<ID2D1Bitmap1> cpu;
    D2D1_MAPPED_RECT mr{};
    if (FAILED(offDc_->CreateBitmap(sz, nullptr, 0, bp, &cpu)) || FAILED(cpu->CopyFromBitmap(nullptr, bmp, nullptr)) ||
        FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ, &mr))) return false;
    const size_t row = (size_t)sz.width * 4;
    px.resize(row * sz.height);
    for (UINT y = 0; y < sz.height; ++y) memcpy(px.data() + y * row, mr.bits + (size_t)y * mr.pitch, row);
    cpu->Unmap();
    return true;
}

bool ClockRenderer::SaveGallery(const std::wstring& path, const std::vector<GalleryRow>& rows, float dpi) {
    if (rows.empty() || (!dcomp_ && !CreateDevices())) return false;
    const float k = dpi / 96.f;   // px -> DIP is 1/k; everything below is laid out in pixels
    constexpr int kLabelH = 20, kPad = 4, kMargin = 12, kMaxSide = 16384;

    ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(dw_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, 13.f / k, L"en-us", &fmt))) return false;
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    // Measure.
    struct Item { ComPtr<IDWriteTextLayout> label; int y = 0, h = 0, crop = 0; };
    std::vector<Item> items(rows.size());
    int W = 480, H = 0;
    for (size_t i = 0; i < rows.size(); ++i) {
        Item& it = items[i];
        if (FAILED(dw_->CreateTextLayout(rows[i].label.c_str(), (UINT32)rows[i].label.size(), fmt.Get(), 100000.f, 100.f, &it.label)))
            return false;
        DWRITE_TEXT_METRICS tm{};
        it.label->GetMetrics(&tm);
        W = std::max(W, (int)std::ceil(tm.widthIncludingTrailingWhitespace * k) + 2 * kMargin);
        if (rows[i].bmp) {
            const D2D1_SIZE_U sz = rows[i].bmp->GetPixelSize();
            it.crop = std::max(0, (int)sz.height - (int)rows[i].srcTop);
            W = std::max(W, (int)sz.width);
        }
        it.y = H;
        it.h = kPad + kLabelH + it.crop + kPad;
        H += it.h;
    }
    if (W > kMaxSide || H > kMaxSide) { Log(L"gallery too large: %dx%d", W, H); return false; }

    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    ComPtr<ID2D1Bitmap1> target;
    if (FAILED(offDc_->CreateBitmap(D2D1::SizeU(W, H), nullptr, 0, bp, &target))) return false;

    offDc_->SetDpi(dpi, dpi);
    offDc_->SetTransform(D2D1::Matrix3x2F::Identity());
    offDc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    ComPtr<ID2D1SolidColorBrush> bgA, bgB, text;
    if (FAILED(offDc_->CreateSolidColorBrush(D2D1::ColorF(0x2B3A55), &bgA)) || FAILED(offDc_->CreateSolidColorBrush(D2D1::ColorF(0x34466A), &bgB)) ||
        FAILED(offDc_->CreateSolidColorBrush(D2D1::ColorF(0xD0D5DE), &text)))
        return false;

    offDc_->SetTarget(target.Get());
    offDc_->BeginDraw();
    offDc_->Clear(D2D1::ColorF(0x2B3A55));
    for (size_t i = 0; i < rows.size(); ++i) {
        const Item& it = items[i];
        offDc_->FillRectangle(D2D1::RectF(0, it.y / k, W / k, (it.y + it.h) / k), (i & 1) ? bgB.Get() : bgA.Get());
        offDc_->DrawTextLayout(D2D1::Point2F(kMargin / k, (it.y + kPad) / k), it.label.Get(), text.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
        if (rows[i].bmp && it.crop > 0) {
            const D2D1_SIZE_U sz = rows[i].bmp->GetPixelSize();
            const int top = (int)rows[i].srcTop, y = it.y + kPad + kLabelH;
            const D2D1_RECT_F src = D2D1::RectF(0, top / k, sz.width / k, sz.height / k);
            const D2D1_RECT_F dst = D2D1::RectF(0, y / k, sz.width / k, (y + it.crop) / k);
            offDc_->DrawBitmap(rows[i].bmp.Get(), &dst, 1.f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, &src, nullptr);
        }
    }
    HRESULT hr = offDc_->EndDraw();
    offDc_->SetTarget(nullptr);
    if (FAILED(hr)) { Log(L"gallery draw failed 0x%08X", hr); return false; }
    return SavePng(target.Get(), W, H, dpi, path);
}

// Decodes an image once (kept for the next call) as premultiplied BGRA pixels.
const ClockRenderer::Image* ClockRenderer::DecodeImage(const std::wstring& path) {
    for (const auto& im : images_) if (im.path == path) return &im;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> fr;
    ComPtr<IWICFormatConverter> conv;
    Image im;
    im.path = path;
    if (FAILED(wic_->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &fr)) || FAILED(wic_->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(fr.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                WICBitmapPaletteTypeCustom)) ||
        FAILED(conv->GetSize(&im.w, &im.h))) {
        Log(L"preview: could not load %s", path.c_str());
        return nullptr;
    }
    im.px.resize((size_t)im.w * im.h * 4);
    if (FAILED(conv->CopyPixels(nullptr, im.w * 4, (UINT)im.px.size(), im.px.data()))) return nullptr;
    images_.push_back(std::move(im));
    return &images_.back();
}

bool ClockRenderer::SampleImage(const std::wstring& path, SIZE mon, const RECT& rc, WallpaperSample& out) {
    const Image* im = DecodeImage(path);
    if (!im || rc.right <= rc.left || rc.bottom <= rc.top) return false;
    // The image fills the monitor (cropped), as the desktop's "fill" mode shows it.
    const double s = std::max((double)mon.cx / im->w, (double)mon.cy / im->h);
    const double ox = (mon.cx - im->w * s) / 2, oy = FillTop(mon.cy, im->h * s);
    auto lin = [](int v) { return SrgbToLinear(v / 255.0); };
    double r = 0, g = 0, b = 0;
    const int kCols = 48, kRows = 16;
    std::vector<double> l;
    l.reserve(kCols * kRows);
    for (int y = 0; y < kRows; ++y)
        for (int x = 0; x < kCols; ++x) {
            const double sx = rc.left + (x + 0.5) * (rc.right - rc.left) / kCols, sy = rc.top + (y + 0.5) * (rc.bottom - rc.top) / kRows;
            const UINT ix = (UINT)std::clamp((sx - ox) / s, 0.0, im->w - 1.0), iy = (UINT)std::clamp((sy - oy) / s, 0.0, im->h - 1.0);
            const BYTE* p = &im->px[((size_t)iy * im->w + ix) * 4];
            const double pb = lin(p[0]), pg = lin(p[1]), pr = lin(p[2]);
            b += pb; g += pg; r += pr;
            l.push_back(LStar(0.2126 * pr + 0.7152 * pg + 0.0722 * pb));
        }
    const double n = kCols * kRows;
    out.r = r / n; out.g = g / n; out.b = b / n;
    out.lightness = LStar(0.2126 * out.r + 0.7152 * out.g + 0.0722 * out.b);
    SetLightSpread(l, out);
    return true;
}

bool ClockRenderer::SaveScene(const std::wstring& path, SIZE mon, const std::vector<SceneWall>& walls, int position,
                              COLORREF bg, const std::vector<ScenePart>& parts, float scale) {
    if (!dcomp_ && !CreateDevices()) return false;
    const UINT W = (UINT)std::lround(mon.cx * scale), H = (UINT)std::lround(mon.cy * scale);
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    ComPtr<ID2D1Bitmap1> target;
    if (FAILED(offDc_->CreateBitmap(D2D1::SizeU(W, H), nullptr, 0, bp, &target))) return false;
    offDc_->SetTarget(target.Get());
    offDc_->SetDpi(96.f, 96.f);
    offDc_->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale));   // monitor px -> output px
    offDc_->BeginDraw();
    offDc_->Clear(D2D1::ColorF(GetRValue(bg) / 255.f, GetGValue(bg) / 255.f, GetBValue(bg) / 255.f));
    for (const SceneWall& w : walls) {
        const Image* im = w.path.empty() ? nullptr : DecodeImage(w.path);
        if (!im || w.opacity <= 0) continue;
        ComPtr<ID2D1Bitmap1> wall;   // 1 DIP per image pixel
        const D2D1_BITMAP_PROPERTIES1 wp = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        if (FAILED(offDc_->CreateBitmap(D2D1::SizeU(im->w, im->h), im->px.data(), im->w * 4, wp, &wall))) continue;
        // DESKTOP_WALLPAPER_POSITION: 0 centre, 2 stretch, 3 fit; fill (4) for the rest (span and
        // tile roughly).
        const float iw = (float)im->w, ih = (float)im->h, mw = (float)mon.cx, mh = (float)mon.cy;
        float dw = iw * std::max(mw / iw, mh / ih), dh = ih * std::max(mw / iw, mh / ih);
        if (position == 0) { dw = iw; dh = ih; }
        else if (position == 2) { dw = mw; dh = mh; }
        else if (position == 3) { dw = iw * std::min(mw / iw, mh / ih); dh = ih * std::min(mw / iw, mh / ih); }
        const float top = position == 0 || position == 3 ? (mh - dh) / 2 : (float)FillTop(mh, dh);
        const D2D1_RECT_F dst = D2D1::RectF((mw - dw) / 2, top, (mw + dw) / 2, top + dh);
        offDc_->DrawBitmap(wall.Get(), &dst, w.opacity, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
    }
    for (const ScenePart& p : parts) {
        if (!p.bmp || p.opacity <= 0) continue;
        const D2D1_SIZE_U s = p.bmp->GetPixelSize();
        const D2D1_RECT_F dst = D2D1::RectF(p.pos.x, p.pos.y, p.pos.x + (float)s.width, p.pos.y + (float)s.height);
        const bool rows = p.top < p.bottom;
        if (rows) offDc_->PushAxisAlignedClip(D2D1::RectF(0, p.top, (float)mon.cx, p.bottom), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        offDc_->DrawBitmap(p.bmp, &dst, p.opacity, D2D1_INTERPOLATION_MODE_LINEAR, nullptr, nullptr);
        if (rows) offDc_->PopAxisAlignedClip();
    }
    const HRESULT hr = offDc_->EndDraw();
    offDc_->SetTarget(nullptr);
    offDc_->SetTransform(D2D1::Matrix3x2F::Identity());
    if (FAILED(hr)) { Log(L"preview draw failed 0x%08X", hr); return false; }
    return SavePng(target.Get(), W, H, 96.f, path);
}

bool ClockRenderer::RenderPreview(const PreviewScene& scene, SIZE px, const std::vector<ScenePart>& parts,
                                  std::vector<BYTE>& pbgra, UINT& pitch) {
    if (px.cx <= 0 || px.cy <= 0 || px.cx > 8192 || px.cy > 8192) return false;
    if (!dcomp_ && !CreateDevices()) return false;
    const double monW = std::max(1L, scene.mon.right - scene.mon.left);
    const double k = px.cx / monW;   // preview px per monitor px
    // The wallpaper, decoded once for this file (and its time), mode and size.
    FILETIME mt{};
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!scene.path.empty() && GetFileAttributesExW(scene.path.c_str(), GetFileExInfoStandard, &fad)) mt = fad.ftLastWriteTime;
    wchar_t tail[192];
    swprintf_s(tail, L"|%d|%08X|%ld,%ld,%ld,%ld|%ld,%ld,%ld,%ld|%ldx%ld|%08X%08X", scene.position, (unsigned)scene.bg, scene.mon.left,
               scene.mon.top, scene.mon.right, scene.mon.bottom, scene.virt.left, scene.virt.top, scene.virt.right, scene.virt.bottom,
               px.cx, px.cy, mt.dwHighDateTime, mt.dwLowDateTime);
    const std::wstring key = scene.path + tail;
    if (previewCache_.key != key) {
        previewCache_ = PreviewCache();
        previewCache_.key = key;
        BackdropImage img;
        if (!scene.path.empty() && LoadBackdrop(scene.path, scene.position, scene.mon, scene.virt, k, POINT{ 0, 0 }, img))
            previewCache_.img = img;   // (unreadable: the colour alone)
    }
    const UINT W = (UINT)px.cx, H = (UINT)px.cy;
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    ComPtr<ID2D1Bitmap1> target;
    if (FAILED(offDc_->CreateBitmap(D2D1::SizeU(W, H), nullptr, 0, bp, &target))) return false;
    offDc_->SetTarget(target.Get());
    offDc_->SetDpi(96.f, 96.f);
    offDc_->SetTransform(D2D1::Matrix3x2F::Identity());
    offDc_->BeginDraw();
    PaintBackdrop(offDc_.Get(), previewCache_.img, scene.bg, px, scene.dim, scene.gradient);
    offDc_->SetTransform(D2D1::Matrix3x2F::Scale((float)k, (float)k));   // monitor px -> preview px
    for (const ScenePart& p : parts) {
        if (!p.bmp || p.opacity <= 0) continue;
        const D2D1_SIZE_U s = p.bmp->GetPixelSize();
        const D2D1_RECT_F dst = D2D1::RectF(p.pos.x, p.pos.y, p.pos.x + (float)s.width, p.pos.y + (float)s.height);
        offDc_->DrawBitmap(p.bmp, &dst, p.opacity, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
    }
    const HRESULT hr = offDc_->EndDraw();
    offDc_->SetTarget(nullptr);
    offDc_->SetTransform(D2D1::Matrix3x2F::Identity());
    if (FAILED(hr)) { Log(L"preview draw failed 0x%08X", hr); return false; }
    // Read back through a CPU-readable copy.
    const D2D1_BITMAP_PROPERTIES1 rp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
    ComPtr<ID2D1Bitmap1> cpu;
    if (FAILED(offDc_->CreateBitmap(D2D1::SizeU(W, H), nullptr, 0, rp, &cpu)) || FAILED(cpu->CopyFromBitmap(nullptr, target.Get(), nullptr)))
        return false;
    D2D1_MAPPED_RECT mr{};
    if (FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ, &mr))) return false;
    pitch = W * 4;
    pbgra.resize((size_t)pitch * H);
    for (UINT y = 0; y < H; ++y) memcpy(pbgra.data() + (size_t)y * pitch, mr.bits + (size_t)y * mr.pitch, pitch);
    cpu->Unmap();
    return true;
}

bool ClockRenderer::SavePng(ID2D1Bitmap1* target, UINT W, UINT H, float dpi, const std::wstring& path) {
    // Read the pixels back through a CPU-readable copy.
    const D2D1_BITMAP_PROPERTIES1 rp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    ComPtr<ID2D1Bitmap1> cpu;
    if (FAILED(offDc_->CreateBitmap(D2D1::SizeU(W, H), nullptr, 0, rp, &cpu))) return false;
    if (FAILED(cpu->CopyFromBitmap(nullptr, target, nullptr))) return false;
    D2D1_MAPPED_RECT mr{};
    if (FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ, &mr))) return false;

    // The images are opaque, so premultiplied and straight BGRA are the same bytes.
    bool ok = false;
    ComPtr<IWICBitmap> wb;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> enc;
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> props;
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    if (SUCCEEDED(wic_->CreateBitmapFromMemory(W, H, GUID_WICPixelFormat32bppBGRA, mr.pitch, mr.pitch * H, mr.bits, &wb)) &&
        SUCCEEDED(wic_->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(wic_->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
        SUCCEEDED(enc->CreateNewFrame(&frame, &props)) &&
        SUCCEEDED(frame->Initialize(props.Get())) &&
        SUCCEEDED(frame->SetSize(W, H)) &&
        SUCCEEDED(frame->SetPixelFormat(&pf)) &&
        SUCCEEDED(frame->WriteSource(wb.Get(), nullptr)) &&
        SUCCEEDED(frame->Commit()) &&
        SUCCEEDED(enc->Commit()))
        ok = true;
    cpu->Unmap();
    if (!ok) Log(L"PNG encode failed: %s", path.c_str());
    return ok;
}

// Half sun on the horizon with rays, and an arrow below it: up for sunrise, down for sunset.
// x: left edge of the icon's box; baseline: the line's baseline (DIPs). Centred on cap height
// like the Segoe UI Symbol glyphs; the horizon and the arrow's stem sit on whole pixels.
void ClockRenderer::DrawSunIcon(ID2D1SolidColorBrush* brush, float x, float baseline, float capH, bool sunrise, float dpi) {
    if (!roundCaps_) {
        const D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                           D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        d2d_->CreateStrokeStyle(p, nullptr, 0, &roundCaps_);
    }
    const float k = dpi / 96.f;
    const float s = capH * kSunIconScale;
    const float r = s * 0.25f;
    const float wpx = std::max(1.f, std::round(s * 0.10f * k));   // stroke, whole pixels (= the weather icons')
    const float w = wpx / k;
    auto snapLine = [&](float v) { return (std::round(v * k - wpx / 2.f) + wpx / 2.f) / k; };   // stroke centre on the pixel grid
    const float top = -1.9f * r, bot = 0.62f * s;
    const float hy = (baseline - capH / 2.f) - (top + bot) / 2.f;
    const float cx = snapLine(x + capH * kIconPad + s * kSunIconWidth / 2.f);
    const float sunY = hy - w * 0.6f;

    // Half disc
    ComPtr<ID2D1PathGeometry> disc;
    ComPtr<ID2D1GeometrySink> sink;
    if (SUCCEEDED(d2d_->CreatePathGeometry(&disc)) && SUCCEEDED(disc->Open(&sink))) {
        sink->BeginFigure(D2D1::Point2F(cx - r, sunY), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + r, sunY), D2D1::SizeF(r, r), 0.f,
                                      D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        offDc_->FillGeometry(disc.Get(), brush);
    }
    // Rays
    for (float deg : { 200.f, 245.f, 270.f, 295.f, 340.f }) {
        const float a = deg * 3.14159265f / 180.f;
        const float r1 = r * 1.45f, r2 = r * 1.9f;
        offDc_->DrawLine(D2D1::Point2F(cx + r1 * std::cos(a), sunY + r1 * std::sin(a)),
                         D2D1::Point2F(cx + r2 * std::cos(a), sunY + r2 * std::sin(a)), brush, w, roundCaps_.Get());
    }
    // Horizon
    const float hl = snapLine(hy + s * 0.08f);
    offDc_->DrawLine(D2D1::Point2F(cx - s * 0.6f, hl), D2D1::Point2F(cx + s * 0.6f, hl), brush, w, roundCaps_.Get());
    // Arrow
    const float a0 = hl + s * 0.2f, a1 = hy + bot;
    const float tip = sunrise ? a0 : a1, tail = sunrise ? a1 : a0;
    const float dir = sunrise ? 1.f : -1.f, aw = s * 0.21f;
    offDc_->DrawLine(D2D1::Point2F(cx, tail), D2D1::Point2F(cx, tip), brush, w, roundCaps_.Get());
    offDc_->DrawLine(D2D1::Point2F(cx - aw, tip + dir * aw), D2D1::Point2F(cx, tip), brush, w, roundCaps_.Get());
    offDc_->DrawLine(D2D1::Point2F(cx + aw, tip + dir * aw), D2D1::Point2F(cx, tip), brush, w, roundCaps_.Get());
}

// One of the weather icons (icons.cpp), scaled to the line: icon units -> DIPs, centred on the
// cap height like the sunrise/sunset icon. x: left edge of its inline box.
void ClockRenderer::DrawWeatherIcon(ID2D1SolidColorBrush* brush, float x, float baseline, float capH, wchar_t kind) {
    ComPtr<ID2D1Geometry> g;
    for (auto& e : iconGeo_) if (e.first == kind) g = e.second;
    if (!g) {
        g = icon::Build(d2d_.Get(), kind);
        if (!g) return;
        iconGeo_.push_back({ kind, g });
    }
    const float s = capH * kSunIconScale;
    D2D1_MATRIX_3X2_F old;
    offDc_->GetTransform(&old);
    offDc_->SetTransform(D2D1::Matrix3x2F::Scale(s, s) *
                         D2D1::Matrix3x2F::Translation(x + capH * kIconPad, baseline - capH / 2.f - s / 2.f) * old);
    offDc_->FillGeometry(g.Get(), brush);
    offDc_->SetTransform(old);
}

ClockRenderer::Target* ClockRenderer::EnsureTarget(HWND hwnd) {
    if (!dcomp_ && !CreateDevices()) return nullptr;
    for (auto& t : targets_) if (t->hwnd == hwnd) return t.get();
    // Targets of windows that no longer exist (Explorer took them down) are dropped here.
    std::erase_if(targets_, [](const auto& t) { return !IsWindow(t->hwnd); });
    auto made = std::make_unique<Target>();
    Target& t = *made;
    t.hwnd = hwnd;
    HRESULT hr = dcomp_->CreateTargetForHwnd(hwnd, TRUE, &t.target);
    if (FAILED(hr)) { Log(L"CreateTargetForHwnd failed 0x%08X", hr); return nullptr; }
    if (FAILED(dcomp_->CreateVisual(&t.root)) || FAILED(dcomp_->CreateVisual(&t.fx)) ||
        FAILED(dcomp_->CreateVisual(&t.visual)) || FAILED(dcomp_->CreateVisual(&t.badge)))
        return nullptr;
    t.root->AddVisual(t.fx.Get(), FALSE, nullptr);
    t.root->AddVisual(t.visual.Get(), TRUE, t.fx.Get());   // the text above the effects
    t.root->AddVisual(t.badge.Get(), TRUE, t.visual.Get());   // and the badge above the text
    t.target->SetRoot(t.root.Get());
    targets_.push_back(std::move(made));
    return targets_.back().get();
}

IDCompositionVisual* ClockRenderer::FxLayer(HWND hwnd, std::vector<ComPtr<IUnknown>>** keep) {
    Target* t = EnsureTarget(hwnd);
    if (!t) return nullptr;
    if (keep) *keep = &t->fxKeep;
    return t->fx.Get();
}

void ClockRenderer::SetFxShown(HWND hwnd, bool shown, double fadeSeconds) {
    Target* t = EnsureTarget(hwnd);
    if (!t || t->fxShown == shown) return;
    if (!shown) {
        t->root->RemoveVisual(t->fx.Get());
    } else {
        t->root->AddVisual(t->fx.Get(), FALSE, t->visual.Get());   // just below the text, as EnsureTarget put it
        ComPtr<IDCompositionEffectGroup> group;
        ComPtr<IDCompositionAnimation> fade = fadeSeconds > 0 ? Ease(fadeSeconds, 0.f, 1.f) : nullptr;
        if (fade && SUCCEEDED(dcomp_->CreateEffectGroup(&group)) && SUCCEEDED(group->SetOpacity(fade.Get())) &&
            SUCCEEDED(t->fx->SetEffect(group.Get()))) {
            t->fxRevealGroup = group;   // (replaces the build's own fade-in group, long finished)
            t->fxRevealFade = fade;
        }
    }
    t->fxShown = shown;
    weatherfx::SetPaused(hwnd, !shown);   // rain draws its own frames: none while out of the tree
    Commit();
}

bool ClockRenderer::Conceal(HWND hwnd) {
    Target* t = EnsureTarget(hwnd);
    ComPtr<IDCompositionEffectGroup> group;
    if (!t || FAILED(dcomp_->CreateEffectGroup(&group)) || FAILED(group->SetOpacity(0.f)) ||
        FAILED(t->root->SetEffect(group.Get())))
        return false;
    t->rootGroup = group;
    return true;
}

bool ClockRenderer::Reveal(HWND hwnd, double seconds) {
    for (auto& each : targets_) {
        Target& t = *each;
        if (t.hwnd != hwnd || !t.rootGroup) continue;   // (a target made since, after a lost device, is solid)
        ComPtr<IDCompositionAnimation> fade = seconds > 0 ? Ease(seconds, 0.f, 1.f) : nullptr;
        if (fade && SUCCEEDED(t.rootGroup->SetOpacity(fade.Get()))) {
            t.rootFade = fade;
            return true;
        }
        t.root->SetEffect(nullptr);
        t.rootGroup.Reset();
        t.rootFade.Reset();
        return true;
    }
    return false;
}

void ClockRenderer::ShowBadge(HWND hwnd, const std::wstring& text, bool amber, int x, int y, float side, float dpi) {
    Target* t = EnsureTarget(hwnd);
    if (!t) return;
    const std::wstring key = text + (amber ? L"|amber|" : L"|") + std::to_wstring(dpi);
    if (text.empty()) {
        if (t->badgeKey.empty()) return;
        // Faded out by DWM; the invisible pill (a few KB) stays until the next one replaces it.
        ComPtr<IDCompositionAnimation> fade = Ease(0.6, 1.f, 0.f);
        if (!t->badgeGroup || !fade || FAILED(t->badgeGroup->SetOpacity(fade.Get()))) {
            t->badge->SetContent(nullptr);
            t->badgeSurface.Reset();
        }
        t->badgeKey.clear();
        Commit();
        return;
    }
    if (key != t->badgeKey) {
        // Small bold capitals on a dark translucent pill: readable on any wallpaper, and plainly
        // not part of the clock.
        const float k = dpi / 96.f, size = 11.f, padX = 9.f, padY = 4.f;
        ComPtr<IDWriteTextLayout> lay = MakeLayout(text, dateFamily_, DWRITE_FONT_WEIGHT_BOLD, size, 8.f, L"");
        if (!lay) return;
        DWRITE_TEXT_METRICS m{};
        lay->GetMetrics(&m);
        const int W = (int)std::ceil((m.width + 2 * padX) * k), H = (int)std::ceil((m.height + 2 * padY) * k);
        ComPtr<IDCompositionSurface> s;
        if (FAILED(dcomp_->CreateSurface(W, H, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &s))) return;
        ComPtr<ID2D1DeviceContext> dc;
        POINT off{};
        if (FAILED(s->BeginDraw(nullptr, IID_PPV_ARGS(&dc), &off))) return;
        dc->SetDpi(96, 96);
        dc->SetTransform(D2D1::Matrix3x2F::Translation((float)off.x, (float)off.y));
        dc->Clear(D2D1::ColorF(0, 0, 0, 0));
        ComPtr<ID2D1SolidColorBrush> bg, fg;
        dc->CreateSolidColorBrush(D2D1::ColorF(0.08f, 0.08f, 0.10f, 0.72f), &bg);
        dc->CreateSolidColorBrush(amber ? D2D1::ColorF(1.0f, 0.72f, 0.18f, 1.f) : D2D1::ColorF(0.86f, 0.87f, 0.92f, 1.f), &fg);   // (not theme colours)
        if (bg && fg) {
            dc->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0, 0, (float)W, (float)H), H / 2.f, H / 2.f), bg.Get());
            dc->SetTransform(D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation((float)off.x, (float)off.y));
            dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            dc->DrawTextLayout(D2D1::Point2F(padX, padY), lay.Get(), fg.Get());
        }
        if (FAILED(s->EndDraw())) return;
        t->badgeSurface = s;
        t->badgeW = W; t->badgeH = H;
        t->badge->SetContent(s.Get());
        if (!t->badgeGroup && SUCCEEDED(dcomp_->CreateEffectGroup(&t->badgeGroup))) t->badge->SetEffect(t->badgeGroup.Get());
        if (t->badgeGroup) t->badgeGroup->SetOpacity(1.f);   // (an earlier fade-out left it at 0)
        t->badgeKey = key;
    }
    t->badge->SetOffsetX((float)(x - (int)(t->badgeW * side)));
    t->badge->SetOffsetY((float)y);
    Commit();
}

bool ClockRenderer::Commit() {
    if (!dcomp_) return false;
    HRESULT hr = dcomp_->Commit();
    if (FAILED(hr)) { CommitFailed(hr); return false; }
    return true;
}

// Copies a frame bitmap 1:1 into a composition surface of the same size.
bool ClockRenderer::CopyToSurface(IDCompositionSurface* surface, ID2D1Bitmap1* bmp) {
    ComPtr<ID2D1DeviceContext> dc;
    POINT off{};
    HRESULT hr = surface->BeginDraw(nullptr, IID_PPV_ARGS(&dc), &off);
    if (FAILED(hr)) { Log(L"surface BeginDraw failed 0x%08X", hr); return false; }
    const D2D1_SIZE_U sz = bmp->GetPixelSize();
    dc->SetDpi(96, 96);   // pixels
    dc->SetTransform(D2D1::Matrix3x2F::Translation((float)off.x, (float)off.y));
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc->DrawBitmap(bmp, D2D1::RectF(0, 0, (float)sz.width, (float)sz.height), 1.f,
                   D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr, nullptr);
    return SUCCEEDED(surface->EndDraw());
}

bool ClockRenderer::ShowFrame(HWND hwnd, ID2D1Bitmap1* bmp, POINT pos) {
    Target* t = EnsureTarget(hwnd);
    if (!t) return false;
    const D2D1_SIZE_U sz = bmp->GetPixelSize();
    if (!t->surface || (int)sz.width != t->surfaceW || (int)sz.height != t->surfaceH) {
        t->surface.Reset();
        HRESULT hr = dcomp_->CreateSurface(sz.width, sz.height, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &t->surface);
        if (FAILED(hr)) { Log(L"CreateSurface failed 0x%08X", hr); return false; }
        t->surfaceW = sz.width; t->surfaceH = sz.height;
    }
    if (!CopyToSurface(t->surface.Get(), bmp)) return false;
    // Drop any transition visuals and show the static frame, in one atomic commit.
    t->visual->RemoveAllVisuals();
    t->anim.clear();
    t->visual->SetContent(t->surface.Get());
    t->visual->SetOffsetX((float)pos.x);
    t->visual->SetOffsetY((float)pos.y);
    HRESULT hr = dcomp_->Commit();
    if (FAILED(hr)) { CommitFailed(hr); return false; }
    return true;
}

// Where the image goes in surface px (whole pixels, so a filling image has no blended edge) and
// the picture itself, scaled to that size when it shrinks.
bool ClockRenderer::LoadBackdrop(const std::wstring& path, int position, const RECT& mon, const RECT& virt, double k,
                                 POINT shift, BackdropImage& out) {
    const double mw = std::max(1L, mon.right - mon.left), mh = std::max(1L, mon.bottom - mon.top);
    ComPtr<ID2D1Bitmap1>& bmp = out.bmp;
    double& L = out.L; double& T = out.T; double& R = out.R; double& B = out.B;
    bool& tile = out.tile;
    if (!path.empty()) {
        ComPtr<IWICBitmapDecoder> dec;
        ComPtr<IWICBitmapFrameDecode> fr;
        UINT iw = 0, ih = 0;
        if (FAILED(wic_->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
            FAILED(dec->GetFrame(0, &fr)) || FAILED(fr->GetSize(&iw, &ih)) || !iw || !ih) {
            Log(L"screensaver: could not read the wallpaper, black instead");
            return false;
        }
        // DESKTOP_WALLPAPER_POSITION: 0 centre, 1 tile, 2 stretch, 3 fit, 4 fill, 5 span; in monitor px.
        double w = iw, h = ih, x = (mw - iw) / 2, y = (mh - ih) / 2;
        const double vw = std::max(1L, virt.right - virt.left), vh = std::max(1L, virt.bottom - virt.top);
        switch (position) {
        case 0: break;
        case 1: tile = true; x = virt.left - mon.left; y = virt.top - mon.top; break;
        case 2: w = mw; h = mh; x = y = 0; break;
        case 3: { const double s = std::min(mw / iw, mh / ih); w = iw * s; h = ih * s; x = (mw - w) / 2; y = (mh - h) / 2; break; }
        case 5: { const double s = std::max(vw / iw, vh / ih); w = iw * s; h = ih * s;
                  x = (vw - w) / 2 + virt.left - mon.left; y = (vh - h) / 2 + virt.top - mon.top; break; }
        default: { const double s = std::max(mw / iw, mh / ih); w = iw * s; h = ih * s; x = (mw - w) / 2; y = FillTop(mh, h); break; }
        }
        L = std::floor(x * k + shift.x + 1e-3); T = std::floor(y * k + shift.y + 1e-3);
        R = std::ceil((x + w) * k + shift.x - 1e-3); B = std::ceil((y + h) * k + shift.y - 1e-3);
        const UINT tw = (UINT)std::clamp(R - L, 1.0, 16384.0), th = (UINT)std::clamp(B - T, 1.0, 16384.0);
        ComPtr<IWICBitmapSource> src = fr;
        ComPtr<IWICBitmapScaler> scaler;
        if ((tw < iw || th < ih) && SUCCEEDED(wic_->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(fr.Get(), tw, th, WICBitmapInterpolationModeFant)))
            src = scaler;
        ComPtr<IWICFormatConverter> conv;
        const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        if (FAILED(wic_->CreateFormatConverter(&conv)) ||
            FAILED(conv->Initialize(src.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                    WICBitmapPaletteTypeCustom)) ||
            FAILED(offDc_->CreateBitmapFromWicBitmap(conv.Get(), &bp, &bmp))) {
            Log(L"screensaver: could not decode the wallpaper, black instead");
            return false;
        }
    }
    return true;
}

// The background colour, the image over it and the darkening, into a dc whose origin is the surface's.
void ClockRenderer::PaintBackdrop(ID2D1DeviceContext* dc, const BackdropImage& img, COLORREF bg, SIZE size, double dim, bool gradient) {
    const D2D1_RECT_F all = D2D1::RectF(0, 0, (float)size.cx, (float)size.cy);
    dc->PushAxisAlignedClip(all, D2D1_ANTIALIAS_MODE_ALIASED);
    dc->Clear(D2D1::ColorF(GetRValue(bg) / 255.f, GetGValue(bg) / 255.f, GetBValue(bg) / 255.f));
    if (gradient) {   // --settings-shot: a made-up deep-blue wallpaper with two soft glows
        const float w = (float)size.cx, h = (float)size.cy;
        auto fill = [&](ID2D1Brush* b) { dc->FillRectangle(all, b); };
        auto rgb = [](int r, int g, int b, float a = 1.f) { return D2D1::ColorF(r / 255.f, g / 255.f, b / 255.f, a); };
        const D2D1_GRADIENT_STOP base[] = { { 0.f, rgb(0x0F, 0x11, 0x33) }, { 0.55f, rgb(0x1B, 0x15, 0x50) }, { 1.f, rgb(0x0B, 0x0A, 0x22) } };
        ComPtr<ID2D1GradientStopCollection> sc;
        ComPtr<ID2D1LinearGradientBrush> lin;
        if (SUCCEEDED(dc->CreateGradientStopCollection(base, 3, &sc)) &&
            SUCCEEDED(dc->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ w * 0.4f, 0 }, { w * 0.6f, h }), sc.Get(), &lin)))
            fill(lin.Get());
        auto glow = [&](float cx, float cy, float rx, float ry, D2D1_COLOR_F c) {
            const D2D1_GRADIENT_STOP st[] = { { 0.f, c }, { 1.f, D2D1::ColorF(c.r, c.g, c.b, 0.f) } };
            ComPtr<ID2D1GradientStopCollection> gc;
            ComPtr<ID2D1RadialGradientBrush> rad;
            if (SUCCEEDED(dc->CreateGradientStopCollection(st, 2, &gc)) &&
                SUCCEEDED(dc->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({ cx, cy }, { 0, 0 }, rx, ry), gc.Get(), &rad)))
                fill(rad.Get());
        };
        glow(w * 0.82f, h * 0.18f, w * 0.6f, h * 0.45f, rgb(0x4A, 0x2F, 0x9A));
        glow(w * 0.12f, h * 0.88f, w * 0.55f, h * 0.40f, rgb(0x8A, 0x34, 0x66));
    }
    if (img.bmp && img.tile) {
        ComPtr<ID2D1BitmapBrush> brush;
        const D2D1_BITMAP_BRUSH_PROPERTIES bbp = D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP,
                                                                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        if (SUCCEEDED(dc->CreateBitmapBrush(img.bmp.Get(), bbp,
                                            D2D1::BrushProperties(1.f, D2D1::Matrix3x2F::Translation((float)img.L, (float)img.T)), &brush)))
            dc->FillRectangle(all, brush.Get());
    } else if (img.bmp) {
        const D2D1_RECT_F dst = D2D1::RectF((float)img.L, (float)img.T, (float)img.R, (float)img.B);
        // LoadBackdrop already scaled a shrinking image to exactly this size: then it is a plain copy,
        // and high-quality cubic would only cost time (a 4K wallpaper on the software device).
        const D2D1_SIZE_U px = img.bmp->GetPixelSize();
        const bool exact = px.width == (UINT32)(img.R - img.L) && px.height == (UINT32)(img.B - img.T);
        dc->DrawBitmap(img.bmp.Get(), &dst, 1.f,
                       exact ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
    }
    if (dim > 0) {   // darkened as a black layer: sRGB values scaled by 1 - dim (what SampleWallpaper's dim assumes)
        ComPtr<ID2D1SolidColorBrush> black;
        if (SUCCEEDED(dc->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, (float)std::clamp(dim, 0.0, 1.0)), &black)))
            dc->FillRectangle(all, black.Get());
    }
    dc->PopAxisAlignedClip();
}

bool ClockRenderer::ShowBackdrop(HWND hwnd, const std::wstring& path, int position, COLORREF bg, const RECT& mon,
                                 const RECT& virt, SIZE size, double k, POINT shift, double dim) {
    Target* t = EnsureTarget(hwnd);
    if (!t || size.cx <= 0 || size.cy <= 0 || k <= 0) return false;
    BackdropImage img;
    if (!LoadBackdrop(path, position, mon, virt, k, shift, img)) return false;
    ComPtr<IDCompositionSurface> surface;
    if (FAILED(dcomp_->CreateSurface(size.cx, size.cy, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_IGNORE, &surface))) return false;
    ComPtr<ID2D1DeviceContext> dc;
    POINT off{};
    if (FAILED(surface->BeginDraw(nullptr, IID_PPV_ARGS(&dc), &off))) return false;
    dc->SetDpi(96, 96);
    dc->SetTransform(D2D1::Matrix3x2F::Translation((float)off.x, (float)off.y));
    PaintBackdrop(dc.Get(), img, bg, size, dim);
    if (FAILED(surface->EndDraw())) return false;

    if (!t->backdrop) {
        if (FAILED(dcomp_->CreateVisual(&t->backdrop))) return false;
        // At the very back. With no reference visual, DComp reads insertAbove the other way round:
        // TRUE puts it below every sibling, FALSE on top of them (it then hid the clock).
        t->root->AddVisual(t->backdrop.Get(), TRUE, nullptr);
    }
    t->backdropSurface = surface;
    t->backdrop->SetTransform(D2D1::Matrix3x2F::Identity());   // (ShowSolid stretched it)
    t->backdrop->SetContent(surface.Get());
    return Commit();
}

bool ClockRenderer::ShowSolid(HWND hwnd, SIZE size, COLORREF color) {
    Target* t = EnsureTarget(hwnd);
    if (!t || size.cx <= 0 || size.cy <= 0) return false;
    ComPtr<IDCompositionSurface> surface;
    if (FAILED(dcomp_->CreateSurface(1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_IGNORE, &surface))) return false;
    ComPtr<ID2D1DeviceContext> dc;
    POINT off{};
    if (FAILED(surface->BeginDraw(nullptr, IID_PPV_ARGS(&dc), &off))) return false;
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->Clear(D2D1::ColorF(GetRValue(color) / 255.f, GetGValue(color) / 255.f, GetBValue(color) / 255.f));
    if (FAILED(surface->EndDraw())) return false;
    if (!t->backdrop) {
        if (FAILED(dcomp_->CreateVisual(&t->backdrop))) return false;
        t->root->AddVisual(t->backdrop.Get(), TRUE, nullptr);   // at the very back (see ShowBackdrop)
    }
    // One pixel, stretched: nearest neighbour and hard borders, so the edges don't fade out.
    t->backdrop->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    t->backdrop->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD);
    t->backdrop->SetTransform(D2D1::Matrix3x2F::Scale((float)size.cx, (float)size.cy));
    t->backdropSurface = surface;
    t->backdrop->SetContent(surface.Get());
    return Commit();
}

// from -> to along smoothstep (3u^2 - 2u^3): one cubic segment, evaluated by DWM per frame.
ComPtr<IDCompositionAnimation> ClockRenderer::Ease(double seconds, float from, float to) {
    ComPtr<IDCompositionAnimation> a;
    if (FAILED(dcomp_->CreateAnimation(&a))) return nullptr;
    const double d = seconds, delta = to - from;
    a->AddCubic(0.0, from, 0.f, (float)(3 * delta / (d * d)), (float)(-2 * delta / (d * d * d)));
    a->End(d, to);
    return a;
}

// Opacity for the layer being faded out underneath the one fading in. With the incoming layer
// at opacity s (smoothstep), a pixel of alpha a covered by both composites to
//     a*s + a*o*(1 - a*s)
// which stays exactly a (and its colour lerps linearly) when o = (1 - s) / (1 - a*s).
// That curve isn't a polynomial, so it is approximated by short linear segments.
ComPtr<IDCompositionAnimation> ClockRenderer::FadeOutCurve(double seconds, double textAlpha) {
    ComPtr<IDCompositionAnimation> a;
    if (FAILED(dcomp_->CreateAnimation(&a))) return nullptr;
    auto smooth = [](double u) { return u * u * (3 - 2 * u); };
    auto o = [&](double u) {
        const double s = smooth(u), denom = 1 - textAlpha * s;
        return denom <= 1e-6 ? 0.0 : (1 - s) / denom;
    };
    const int kSegments = 32;
    const double step = seconds / kSegments;
    for (int i = 0; i < kSegments; ++i) {
        const double v0 = o(double(i) / kSegments), v1 = o(double(i + 1) / kSegments);
        a->AddCubic(i * step, (float)v0, (float)((v1 - v0) / step), 0.f, 0.f);
    }
    a->End(seconds, 0.f);
    return a;
}

ComPtr<IDCompositionAnimation> ClockRenderer::EaseAt(double begin, double seconds, float from, float to) {
    ComPtr<IDCompositionAnimation> a;
    if (FAILED(dcomp_->CreateAnimation(&a))) return nullptr;
    const double d = seconds, delta = to - from;
    if (begin > 0) a->AddCubic(0.0, from, 0.f, 0.f, 0.f);
    a->AddCubic(begin, from, 0.f, (float)(3 * delta / (d * d)), (float)(-2 * delta / (d * d * d)));
    a->End(begin + d, to);
    return a;
}

ComPtr<IDCompositionAnimation> ClockRenderer::RollMove(double begin, double seconds, float from, float to) {
    ComPtr<IDCompositionAnimation> a;
    if (FAILED(dcomp_->CreateAnimation(&a))) return nullptr;
    const double d = seconds, delta = to - from;   // 4u^3 up to the middle, then its mirror image: 1/2 + 3v - 6v^2 + 4v^3
    if (begin > 0) a->AddCubic(0.0, from, 0.f, 0.f, 0.f);
    a->AddCubic(begin, from, 0.f, 0.f, (float)(4 * delta / (d * d * d)));
    a->AddCubic(begin + d / 2, (float)(from + delta / 2), (float)(3 * delta / d), (float)(-6 * delta / (d * d)), (float)(4 * delta / (d * d * d)));
    a->End(begin + d, to);
    return a;
}

ComPtr<IDCompositionSurface> ClockRenderer::LayerSurface(ID2D1Bitmap1* bmp) {
    const D2D1_SIZE_U sz = bmp->GetPixelSize();
    ComPtr<IDCompositionSurface> s;
    if (FAILED(dcomp_->CreateSurface(sz.width, sz.height, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &s)) ||
        !CopyToSurface(s.Get(), bmp))
        return nullptr;
    return s;
}

// One rolling character (roll.h): a visual that glides like the characters beside it, in it one clipped visual a band,
// and in each of those the old and the new character, which share their two surfaces and their motion.
bool ClockRenderer::AddRoll(Target& t, const AnimLayer& L, IDCompositionVisual* below, double seconds, ComPtr<IDCompositionVisual>& out) {
    const double begin = L.begin * seconds, length = L.length * seconds, open = roll::kOpen * length;
    const float dx = L.x0 - L.x1, dy = L.y0 - L.y1, pitch = roll::Pitch(L.top, L.bottom), oldY = L.oldY - dy;
    auto keep = [&t](const auto& p) { t.anim.push_back(p); };
    ComPtr<IDCompositionSurface> was = LayerSurface(L.old), now = LayerSurface(L.bmp);
    ComPtr<IDCompositionAnimation> up = RollMove(begin, length, oldY, oldY - pitch), in = RollMove(begin, length, L.y1 + pitch, L.y1);
    ComPtr<IDCompositionVisual> group;
    if (!was || !now || !up || !in || FAILED(dcomp_->CreateVisual(&group))) return false;
    keep(was); keep(now); keep(up); keep(in);
    if (dx != 0) { auto a = Ease(seconds, dx, 0.f); if (!a) return false; group->SetOffsetX(a.Get()); keep(a); }
    if (dy != 0) { auto a = Ease(seconds, dy, 0.f); if (!a) return false; group->SetOffsetY(a.Get()); keep(a); }

    auto add = [&](IDCompositionVisual* band, IDCompositionSurface* what, float x, IDCompositionAnimation* y, IDCompositionAnimation* seen) {
        ComPtr<IDCompositionVisual> v;
        if (FAILED(dcomp_->CreateVisual(&v)) || FAILED(v->SetContent(what)) || FAILED(v->SetOffsetX(x)) || FAILED(v->SetOffsetY(y))) return false;
        if (seen) {
            ComPtr<IDCompositionEffectGroup> fx;
            if (FAILED(dcomp_->CreateEffectGroup(&fx)) || FAILED(fx->SetOpacity(seen)) || FAILED(v->SetEffect(fx.Get()))) return false;
            keep(fx);
        }
        keep(v);
        return SUCCEEDED(band->AddVisual(v.Get(), FALSE, nullptr));
    };
    for (const roll::Band& b : roll::Bands(L.top, L.bottom)) {
        ComPtr<IDCompositionVisual> band;
        ComPtr<IDCompositionAnimation> leaving, coming;
        if (FAILED(dcomp_->CreateVisual(&band)) || FAILED(band->SetClip(D2D1::RectF(-16384.f, b.top, 16384.f, b.bottom))) ||
            FAILED(band->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD)))   // no seam between bands while the window glides
            return false;
        if (b.seen < 1) {
            leaving = EaseAt(begin, open, 1.f, b.seen);
            coming = EaseAt(begin + length - open, open, b.seen, 1.f);
            if (!leaving || !coming) return false;
            keep(leaving); keep(coming);
        }
        if (!add(band.Get(), was.Get(), L.oldX - dx, up.Get(), leaving.Get()) || !add(band.Get(), now.Get(), L.x1, in.Get(), coming.Get()) ||
            FAILED(group->AddVisual(band.Get(), FALSE, nullptr)))
            return false;
        keep(band);
    }
    if (FAILED(t.visual->AddVisual(group.Get(), TRUE, below))) return false;
    keep(group);
    out = group;
    return true;
}

bool ClockRenderer::Animate(HWND hwnd, const AnimLayer* layers, int count, double seconds, double textAlpha) {
    Target* t = EnsureTarget(hwnd);
    if (!t) return false;
    t->visual->RemoveAllVisuals();
    t->anim.clear();

    // Nothing half-built stays for a later commit to show.
    auto failed = [&] { t->visual->RemoveAllVisuals(); t->anim.clear(); return false; };

    // Fade-outs first (bottom), then fade-ins, rolling characters, and solid layers on top.
    IDCompositionVisual* below = nullptr;
    for (AnimLayer::Kind pass : { AnimLayer::FadeOut, AnimLayer::FadeIn, AnimLayer::Roll, AnimLayer::Solid }) {
        for (int i = 0; i < count; ++i) {
            const AnimLayer& L = layers[i];
            if (L.kind != pass || !L.bmp) continue;
            if (L.kind == AnimLayer::Roll) {
                ComPtr<IDCompositionVisual> v;
                if (!L.old || !AddRoll(*t, L, below, seconds, v)) return failed();
                below = v.Get();   // (kept alive by t->anim)
                continue;
            }
            const D2D1_SIZE_U sz = L.bmp->GetPixelSize();
            ComPtr<IDCompositionSurface> surface;
            ComPtr<IDCompositionVisual> v;
            if (FAILED(dcomp_->CreateSurface(sz.width, sz.height, DXGI_FORMAT_B8G8R8A8_UNORM,
                                             DXGI_ALPHA_MODE_PREMULTIPLIED, &surface)) ||
                !CopyToSurface(surface.Get(), L.bmp) || FAILED(dcomp_->CreateVisual(&v)))
                return failed();
            v->SetContent(surface.Get());
            if (L.x0 == L.x1) v->SetOffsetX(L.x0); else { auto a = Ease(seconds, L.x0, L.x1); v->SetOffsetX(a.Get()); t->anim.push_back(a); }
            if (L.y0 == L.y1) v->SetOffsetY(L.y0); else { auto a = Ease(seconds, L.y0, L.y1); v->SetOffsetY(a.Get()); t->anim.push_back(a); }
            if (L.kind != AnimLayer::Solid) {
                ComPtr<IDCompositionEffectGroup> fx;
                if (FAILED(dcomp_->CreateEffectGroup(&fx))) return failed();
                auto curve = L.kind == AnimLayer::FadeIn ? Ease(seconds, 0.f, 1.f) : FadeOutCurve(seconds, textAlpha);
                fx->SetOpacity(curve.Get());
                v->SetEffect(fx.Get());
                t->anim.push_back(fx);
                t->anim.push_back(curve);
            }
            t->visual->AddVisual(v.Get(), TRUE, below);   // above the previous layer
            below = v.Get();
            t->anim.push_back(surface);
            t->anim.push_back(v);
        }
    }
    // The static frame steps aside in the same commit, so nothing blinks.
    t->visual->SetContent(nullptr);
    t->visual->SetOffsetX(0.f);
    t->visual->SetOffsetY(0.f);
    HRESULT hr = dcomp_->Commit();
    if (FAILED(hr)) { CommitFailed(hr); return false; }
    return true;
}

bool ClockRenderer::LineInkOffset(const FrameLayout& f, Line line, float& offsetDip, UINT32 timeMask, RECT* box, float* widthDip) {
    FrameLayout t = f;   // the line alone, opaque, without shadow
    t.shadow = false; t.guide = false; t.opacity = 100; t.mediaAlpha = 1; t.secondaryAlpha = 1;
    auto bmp = RenderFrame(t, RGB(255, 255, 255), false, line == kDateLine, line == kTimeLine ? timeMask : 0u,
                           line == kWeatherLine, line == kMediaLine);
    if (!bmp) return false;
    const D2D1_SIZE_U sz = bmp->GetPixelSize();
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), f.dpi, f.dpi);
    ComPtr<ID2D1Bitmap1> cpu;
    if (FAILED(offDc_->CreateBitmap(sz, nullptr, 0, bp, &cpu)) || FAILED(cpu->CopyFromBitmap(nullptr, bmp.Get(), nullptr)))
        return false;
    D2D1_MAPPED_RECT mr{};
    if (FAILED(cpu->Map(D2D1_MAP_OPTIONS_READ, &mr))) return false;
    std::vector<BYTE> colMax(sz.width, 0);
    int top = -1, bottom = -1;
    for (UINT y = 0; y < sz.height; ++y) {
        const BYTE* row = mr.bits + (size_t)y * mr.pitch;
        BYTE most = 0;
        for (UINT x = 0; x < sz.width; ++x) {
            colMax[x] = std::max(colMax[x], row[x * 4 + 3]);
            most = std::max(most, row[x * 4 + 3]);
        }
        if (most) { if (top < 0) top = (int)y; bottom = (int)y; }
    }
    cpu->Unmap();
    int first = -1, last = -1;
    for (UINT x = 0; x < sz.width; ++x) if (colMax[x]) { if (first < 0) first = (int)x; last = (int)x; }
    if (first < 0) return false;
    // An outer column with partial coverage is taken as partly inked (vertical stems at the edges).
    const float left = first + 1.f - colMax[first] / 255.f, right = last + colMax[last] / 255.f;
    offsetDip = ((left + right) / 2.f - f.g.anchorX) * 96.f / f.dpi;
    if (box) *box = { first, top, last + 1, bottom + 1 };
    if (widthDip) *widthDip = (right - left) * 96.f / f.dpi;
    return true;
}

// The ink's place relative to the line's whole-pixel origin depends only on the text and its style, so it is
// measured once per text.
bool ClockRenderer::LineInk(const FrameLayout& f, Line line, float originX, UINT32 timeMask, float& offsetDip, float& widthDip) {
    const float axis = f.g.anchorX * 96.f / f.dpi;
    const std::wstring& text = line == kDateLine ? f.dateText : line == kTimeLine ? f.timeText
                             : line == kWeatherLine ? f.weatherText : f.mediaText;
    std::wstring key = std::to_wstring((int)line) + L"|" + std::to_wstring(timeMask) + L"|" + f.styleKey + L"|" + text;
    auto it = std::find_if(lineCache_.begin(), lineCache_.end(), [&](const LineSpan& e) { return e.key == key; });
    if (it == lineCache_.end()) {
        float off = 0, width = 0;
        if (!LineInkOffset(f, line, off, timeMask, nullptr, &width)) return false;
        if (lineCache_.size() >= 64) lineCache_.erase(lineCache_.begin());
        lineCache_.push_back({ key, axis + off - originX, width });
        it = lineCache_.end() - 1;
    }
    // (Read back, also the first time: half a pixel off would else round one way now and the other way later.)
    offsetDip = originX + it->middle - axis;
    widthDip = it->width;
    return true;
}

void ClockRenderer::CentreLines(FrameLayout& f) {
    const float k = f.dpi / 96.f;
    auto snap = [k](float dip) { return std::round(dip * k) / k; };
    if (f.place.corner) {
        // Moves the line so that its ink ends at the anchor.
        auto align = [&](const FrameLayout& of, Line line, D2D1_POINT_2F& origin) {
            float off = 0, width = 0;
            if (LineInk(of, line, origin.x, ~0u, off, width))
                origin.x = snap(origin.x - (off + (f.place.right ? width / 2.f : -width / 2.f)));
        };
        FrameLayout still = f;   // (see PlaceInCorner)
        still.time = f.timeStill;
        still.timeText = f.timeStillText;
        align(still, kTimeLine, f.timeOrigin);
        align(f, kDateLine, f.dateOrigin);
        if (f.weather) align(f, kWeatherLine, f.weatherOrigin);
        if (f.media) align(f, kMediaLine, f.mediaOrigin);
        return;
    }
    auto centre = [&](Line line, D2D1_POINT_2F& origin, UINT32 timeMask = ~0u, float at = 0) {   // at: DIPs right of the centre line
        float off = 0, width = 0;
        if (!LineInk(f, line, origin.x, timeMask, off, width)) return;
        off -= at;
        // A whole line fits wherever its ink is centred: it can start with a lot of nothing (the dark half of a waxing
        // moon). By its colon the time may only move by the room Prepare left on each side.
        if (timeMask != ~0u) off = std::clamp(off, -kLineSlackDip, kLineSlackDip);
        origin.x = snap(origin.x - off);
    };
    if (f.date) centre(kDateLine, f.dateOrigin);
    // The time was placed in Prepare from a measurement at 4 px per DIP; at the frame's own
    // pixels it can still be ~0.7 px off, so it is trued up here too.
    // The colon goes a hair to the right of its place: half-way between two pixels it would else round one way in one
    // minute and the other way in the next, and take the time along.
    if (f.time && f.colonIndex >= 0) centre(kTimeLine, f.timeOrigin, 1u << f.colonIndex, f.colonAt + 0.05f / k);
    else if (f.time) centre(kTimeLine, f.timeOrigin);
    if (f.weather) centre(kWeatherLine, f.weatherOrigin);
    if (f.media) centre(kMediaLine, f.mediaOrigin);
}

bool ClockRenderer::MeasureInk(IDWriteTextLayout* layout, Ink& ink) {
    constexpr float kScale = 4.f;   // px per DIP
    DWRITE_TEXT_METRICS m{};
    if (!layout || FAILED(layout->GetMetrics(&m)) || m.width <= 0) return false;
    const float pad = m.height * 0.5f;   // room for overhangs on both sides
    const UINT W = (UINT)std::ceil((m.width + 2 * pad) * kScale), H = (UINT)std::ceil(m.height * kScale);
    ComPtr<IWICBitmap> wbmp;
    if (FAILED(wic_->CreateBitmap(W, H, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &wbmp))) return false;
    ComPtr<ID2D1RenderTarget> rt;
    const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.f * kScale, 96.f * kScale);
    if (FAILED(d2d_->CreateWicBitmapRenderTarget(wbmp.Get(), props, &rt))) return false;
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush))) return false;
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    rt->DrawTextLayout(D2D1::Point2F(pad, 0), layout, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_NONE);
    if (FAILED(rt->EndDraw())) return false;
    ComPtr<IWICBitmapLock> lock;
    const WICRect all{ 0, 0, (INT)W, (INT)H };
    if (FAILED(wbmp->Lock(&all, WICBitmapLockRead, &lock))) return false;
    UINT stride = 0, size = 0;
    BYTE* bits = nullptr;
    lock->GetStride(&stride);
    if (FAILED(lock->GetDataPointer(&size, &bits))) return false;
    int first = -1, last = -1;
    for (UINT x = 0; x < W; ++x) {
        UINT y = 0;
        while (y < H && !bits[y * stride + x * 4 + 3]) ++y;
        if (y < H) { if (first < 0) first = (int)x; last = (int)x; }
    }
    if (first < 0) return false;
    ink.left = first / kScale - pad;
    ink.right = (last + 1) / kScale - pad;
    return true;
}

// The app icon's clock and hill in one colour: a ring, the hands and a filled hill, 30 px wide in a 32 px icon as
// Windows' own. The hands sit on whole pixels at every size, so they stay sharp at 16 px. Everything else is
// anti-aliased: a pixel is as opaque as the share of its 8 x 8 points inside the drawing. With `grid` 2 it is the icon
// of half the size, drawn twice as fine.
HICON ClockRenderer::MakeTrayIcon(int size, int grid, bool lightTaskbar) {
    const int cells = size / grid;                                      // the icon's size on the grid
    const int w = std::max(1, (int)std::lround(cells * 0.085));         // the hands' width: bold, to read at a glance
    const int hx = (cells - w) / 2;                                     // the pixel column of the minute hand
    const float c = hx + w / 2.f;                                       // the ring's centre
    const float outer = w % 2 ? c : cells * 15 / 32.f, k = outer / 15;  // its outer radius; the 32 px drawing's unit
    const float inner = outer - std::max(1.2f, cells * 0.066f);
    const int hy = (int)std::lround(c - 0.6f * k - w / 2.f);            // the pixel row of the hour hand
    const int up = (int)std::lround(7.6f * k), across = (int)std::lround(5.6f * k);

    // The hill's skyline, from the centre in units of k: rising to the right of the middle, then falling a little.
    // Lower than the app icon's, so that the hands stand clear of it.
    const auto skyline = [](float x) {
        const float x0 = -16, y0 = 11.3f, top = 3, y1 = 8.4f, x2 = 16, y2 = 10;
        const auto ease = [](float u) { u = std::clamp(u, 0.f, 1.f); return u * u * (3 - 2 * u); };
        return x < top ? y0 + (y1 - y0) * ease((x - x0) / (top - x0)) : y1 + (y2 - y1) * ease((x - top) / (x2 - top));
    };
    const auto hand = [&](float x, float y, float x1, float y1) {       // from where they meet to (x1, y1)
        const float h = w / 2.f, mx = hx + h, my = hy + h;
        const float dx = x - std::clamp(x, std::min(mx, x1), std::max(mx, x1));
        const float dy = y - std::clamp(y, std::min(my, y1), std::max(my, y1));
        return w > 2 ? dx * dx + dy * dy <= h * h : std::abs(dx) <= h && std::abs(dy) <= h;   // round ends once there are pixels for them
    };
    const auto inside = [&](float x, float y) {
        const float dx = x - c, dy = y - c, d2 = dx * dx + dy * dy;
        if (d2 > outer * outer) return false;
        return d2 >= inner * inner || dy >= skyline(dx / k) * k || hand(x, y, c, hy + w / 2.f - up) || hand(x, y, c + across, hy + w / 2.f);
    };
    std::vector<BYTE> px((size_t)size * size * 4, lightTaskbar ? 0 : 255);   // straight alpha, as icons want
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            int n = 0;
            for (int s = 0; s < 64; ++s) n += inside((x + (s % 8 + 0.5f) / 8) / grid, (y + (s / 8 + 0.5f) / 8) / grid);
            px[((size_t)y * size + x) * 4 + 3] = (BYTE)(n * 255 / 64);
        }
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!color) return nullptr;
    memcpy(bits, px.data(), px.size());
    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{ TRUE, 0, 0, mask, color };
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return icon;
}
