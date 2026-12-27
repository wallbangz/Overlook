#pragma once
// Internals of the settings window, shared by settingswindow.cpp (model, layout, drawing, input)
// and settingsuia.cpp (UI Automation, so Narrator and other screen readers can use it).
#include <windows.h>
#include <string>
#include <vector>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <wrl/client.h>
#include <d2d1_1.h>
#include <dwrite_3.h>
#include "settingswindow.h"
#include "inifile.h"

// main.cpp: the debug menu's "Copy report" text (versions, monitors, each clock's effect, the
// debug settings in effect; no city, wallpaper, track or path).
std::wstring EffectsReport();

namespace sw {

using Microsoft::WRL::ComPtr;

enum class Kind {
    NavItem,    // a page in the left pane
    Combo,      // drop-down list (the "Settings for" scope selector too)
    EditCombo,  // text box with a list of suggestions
    Toggle,
    Slider,
    Edit,
    Color,      // colour swatch: opens the colour picker
    Button,
    Link,
    Reset,      // "Reset": removes a monitor's override
    Static,     // text only (the DEBUG MODE footer, the Overlook.ini note): never focused or clicked
    Chevron,    // a card's expand/collapse button, or (with subPage) the one that opens a sub-page
};

enum Action { kNone, kUndo, kOpenIni, kAppsDefault, kScope, kUrl, kOpenFolder, kOpenLog, kCopyReport,
              kUpdateStatus, kCheckUpdates, kGetUpdate, kWhatsNew,   // the update check (General page)
              kZipDigest, kCopyDigest,                               // the offered zip's SHA-256: its row, and Copy
              kUseSaver, kSaverNote,                                 // Screensaver page: the button, and the line under it
              kBack,                                                 // the breadcrumb's parent: back from a sub-page
              kFileNote,                                             // the strip saying that Overlook.ini can't be read or saved
              kRestore, kRestoreNote, kRestoreYes, kRestoreNo,      // General: Restore default settings, its line, and the two answers
              kProfile, kProfileName, kNewProfile, kDeleteProfile,   // General: the profile in use, its name, and the two buttons
              kAllSeen,                                              // the title row's "Mark all as seen", for the new settings
              kPlayOne, kPlayAll };                                  // Debug page: play the number change

struct Option { std::wstring value, label; };

// How a Link is drawn: text with a glyph at the end of a row, a whole clickable card (title, line
// under it, open-in-new or chevron glyph), the page footer's help link, or one of the "In Windows:" links in a row.
enum class LinkLook { Inline, Card, Footer, Crumb, Line, Title };   // Crumb: the parent's name in a sub-page's title; Title: at that row's end

struct Ctl {
    int id = 0;                   // stable while the window is open (UI Automation runtime id)
    Kind kind = Kind::Toggle;
    int page = -1;                // -1: always shown (left pane)
    std::wstring key;             // ini key, "" = none
    std::wstring label, desc;     // row title and the line under it
    std::wstring defValue;        // what the app uses when the key is missing
    bool appWide = false;         // read from [Clock] only
    std::wstring dependsOn;       // greyed while this toggle is off ("!Key": while on)
    // Slider
    double lo = 0, hi = 100, step = 1, big = 10;   // the track; the file may hold a value outside it
    double clampLo = -1e300, clampHi = 1e300;      // what the clock clamps the key to (key table)
    int decimals = 0;
    std::wstring unit, zeroText;  // " %", " ms"...; text shown for 0 (e.g. "Off")
    // Combo, EditCombo
    std::vector<Option> options;
    double boxWidth = 0;          // DIPs, 0 = the kind's default
    // Button, Link
    Action action = kNone;
    std::wstring url;             // kUrl: what it opens
    std::wstring args;            // ... and its parameters (control.exe desk.cpl,,@screensaver)
    LinkLook look = LinkLook::Inline;
    wchar_t icon = 0;             // a link card's glyph (Segoe Fluent Icons)
    int owner = -1;               // Reset: index of the setting it resets
    std::wstring monitorId;       // General page: a clock's on/off (HiddenMonitors)
    int exp = 0;                  // Chevron, Restore: the expander it opens and closes (Item::expId); 0 with subPage
    int subPage = -1;             // Chevron: the sub-page it opens (index into subs_)
    bool cardHit = false;         // Chevron: a click anywhere on its card (a header with nothing else) toggles it
    int inExp = 0;                // the expander this control sits inside (Item::expId), 0 = none
    bool collapsed = false;       // inside a closed expander: skipped by layout, focus and UI Automation
                                  // (enabled and visible stay as they are: --ini-test reads them)

    // State
    std::wstring value;           // effective value, as ini text
    bool overridden = false;      // set in the scope's own [Monitor ...] section
    std::wstring allText;         // in a monitor's scope: the value under All monitors, as shown
    std::wstring elsewhere;       // All monitors: "Monitor 2 keeps its own: 16.2 %" (monitors that override it)
    bool tagged = false;          // app-wide, a monitor is chosen, and the row has room for the "All monitors" tag (LayoutPage)
    std::vector<std::wstring> elsewhereSections;   // ... and the sections that do
    bool enabled = true;
    bool visible = true;
    D2D1_RECT_F box{};            // control, DIPs; page controls in content coordinates (before scrolling)
    D2D1_RECT_F card{};           // its row (hit area for toggles)
};

// One line of a page: a section header or a row of controls (left to right; the first one owns the label).
// Card icons Segoe Fluent Icons has no good glyph for, drawn by Window::DrawIcon. They share Item::icon with the
// glyphs: a value below kIcoEnd is one of these, anything else a Segoe Fluent Icons code point.
enum DrawnIcon : wchar_t { kIcoNone, kIcoOpacity, kIcoSecondaryOpacity, kIcoShadow, kIcoWeatherFx, kIcoPosition, kIcoTint,
                           kIcoUnits, kIcoCloud, kIcoLightning, kIcoPin, kIcoMonitor, kIcoPixelShift,
                           kIcoBusy, kIcoEnd };

// kEffectForced / kDebugForced: caution notes (a forced effect ignores the real weather; on the
// Debug page, a forced effect is what shows while Simulate weather is on The real weather).
// kFaint: another, when Opacity leaves the text hard to read on the wallpaper the live preview shows.
enum Note { kStatic, kCityEmpty, kMonitorSpec, kAbout, kEffectsCity, kPreview, kEffectForced, kDebugForced, kFaint };
inline bool IsCaution(Note n) { return n == kEffectForced || n == kDebugForced || n == kFaint; }

struct Item {
    std::wstring header, note;    // header text, or a note line
    Note noteKind = kStatic;      // notes whose text depends on the current values
    std::vector<int> ctls;        // a row: the setting's controls, then its Reset (shown in the bottom strip)
    wchar_t icon = 0;             // the glyph in the card's left column (0: none, the text starts at the card's edge),
                                  // or below kIcoEnd a drawn icon (DrawnIcon)
    const wchar_t* iconText = nullptr;   // instead of a glyph: a few characters in the UI font ("24", "AM", "07"),
                                  // for the time settings, where a symbol says less than a sample of the clock
    D2D1_RECT_F rc{};             // content coordinates; empty = not shown
    float extraH = 0;             // a row's bottom strip ("Only on Monitor 2..." / "... keeps its own"), DIPs
    // Expanders. A header row (expId > 0, its ctls end with a Chevron) is followed by its children: rows or
    // paragraphs with inExp == its expId, drawn inside the same rounded card. In memory only.
    int expId = 0, inExp = 0;
    bool expanded = false;        // header: open now
    bool expUser = false;         // header: the user chose, so it no longer follows the setting
    std::wstring openWhen;        // header, until the user chooses: "" the settings it controls are on, "-" closed (they
                                  // are used less), "update" a newer release is out
    D2D1_RECT_F grp{};            // header and children: the whole card, when open with children
};

struct Page {
    std::wstring name, desc;
    wchar_t icon = 0;
    unsigned tint = 0;            // the nav glyph's colour, 0xRRGGBB (0: the text colour)
    std::vector<Item> items;
    float height = 0;             // content height, DIPs
};

struct Scope {
    std::wstring label;
    int mon = -1;                 // index into monitors_, -1 = all monitors / a section without a connected monitor
    std::wstring section;         // "Clock" or the [Monitor ...] section written to
    bool exists = true;           // the section is already in the file
};

struct Theme {
    D2D1_COLOR_F bg, pane, card, cardHover, cardPress, cardStroke, divider, subRow, text, text2, disabled, accent,
        accentHover, onAccent, link, ctlFill, ctlHover, ctlStroke, ctlStrokeBottom, toggleOff, focus, popup, selFill, track;
    bool dark = false, contrast = false;
    bool mica = false;            // page and nav transparent over the Mica backdrop, cards translucent
};

// One node of the UI Automation tree: a control, or a grouping the window draws without a control of its own
// (the page list, the page, headings, notes, the preview picture, an expander's card, an open drop-down's list
// and its items). Window::UiaTree builds it from the current state; the providers look themselves up in it
// by (type, a, b), which stays the same while the thing exists.
struct UiaNode {
    enum Type { Root, Ctl, Tab, Pane, Breadcrumb, Title, Header, Text, Preview, Expander, PopupList, PopupItem };
    Type type = Root;
    int a = 0, b = 0;             // identity: Ctl a = Ctl::id; Header/Text/Preview a = the item; Expander a = its id;
                                  // PopupList a = the control's id; PopupItem a = the control's id, b = the option
    int ctl = -1;                 // Ctl: its index
    int parent = -1;
    std::vector<int> kids;
    std::wstring name, help;
    int heading = 0;              // 1, 2: a heading's level
    bool live = false;            // a note that changes while the window is open: a polite live region
    bool expanded = false;        // Expander
    int pos = 0, size = 0;        // 1-based place in a set (page list, drop-down items)
    bool selected = false, focused = false;
    RECT rc{};                    // screen px; empty when off screen
    bool offscreen = false;
};

class UiaLink;   // settingsuia.cpp

class Window {
public:
    // ---- for settingsuia.cpp
    HWND hwnd = nullptr;
    std::deque<Ctl> ctls;   // (LoadValues can add rows to it while a caller holds one: they must not move)
    std::vector<int> UiaOrder() const;                 // shown controls, in focus order
    int CtlIndex(int id) const;                        // -1 if gone
    bool Shown(const Ctl& c) const { return c.visible && !c.collapsed; }   // in the tree: not inside a closed expander
    RECT ScreenRect(int i) const;                      // physical px
    RECT ToScreen(const D2D1_RECT_F& r) const;         // DIPs in the client -> screen px
    bool Offscreen(int i) const;
    int FocusIndex() const { return focus_; }
    bool PopupOpenFor(int i) const { return popup_.ctl == i; }
    std::wstring ValueText(int i) const;               // what the control shows ("80 %", "On", "Celsius")
    std::wstring UiaName(int i) const;
    bool HasDot(int lc) const;                         // a card's title has the dot of a monitor's own value
    bool IsNew(int i) const;                           // a setting that came with an update and hasn't been used since
    std::vector<int> NewInside(int i) const;           // such settings on a nav item's page, or behind card i's chevron while it is closed
    float TitleHeight(int lc, float textW) const;      // a card's title: one line, or two in a narrow window
    std::wstring ShownDesc(int i) const;               // the line under the label, as shown
    double SliderValue(int i) const;                   // the value the clock uses, even outside the track
    double SliderMin(int i) const;                     // the track's ends, widened to include that value
    double SliderMax(int i) const;
    bool ToggleOn(int i) const;
    int CurrentPage() const { return page_; }
    void UiaFocus(int i, bool select = false);         // select: a nav item's SelectionItem.Select, which also leaves a sub-page
    void UiaToggle(int i);
    void UiaInvoke(int i);
    void UiaSetRange(int i, double v);
    bool UiaSetValue(int i, const std::wstring& v);
    void UiaExpand(int i, bool open);                  // a drop-down list, or an expander's chevron
    int CtlAtScreen(POINT pt) const;
    std::vector<UiaNode> UiaTree() const;              // the whole tree, [0] is the root
    std::vector<long long> UiaSig() const;             // its shape (types, identities, parents): differs when children changed
    int RowLabelFor(int i) const;                      // a link or button in a row with a hidden label: that label's control, else -1
    std::wstring UiaHelp(int i) const;                 // help text: the line under the label, why it is greyed, "Set for ... only"
    std::wstring UiaItemStatus(int i) const;           // "Set for Monitor 2 only", or "Monitor 2 keeps its own: ..."
    int PopupCtl() const { return popup_.ctl; }        // the open drop-down's control, -1 if none
    int PopupHot() const { return popup_.hot; }
    int PopupSelected() const { return popup_.sel; }
    int PopupItemAt(POINT pt) const;                   // the option under a screen point, -1 if none
    bool UiaSelectOption(int opt);                     // an open list's item: choose it and close
    void UiaPopupShow(int opt);                        // scroll an item into view
    bool UiaIsExpanded(int expId) const { return IsExpanded(expId); }
    void UiaSetExpanded(int expId, bool open) { if (IsExpanded(expId) != open) SetExpanded(expId, open); }
    UiaLink* uia = nullptr;
    bool uiaClosed = false;   // UiaDetach has run: the window is going

    // ---- the window
    Window(HINSTANCE inst, const SettingsHost& host);
    ~Window();
    bool Create();
    void Reloaded();
    void RequestPreview();                             // redraw the live preview soon (coalesced)
    static HMONITOR TargetMonitor();                   // where the window opens
    static RECT Placement();                           // ... and its rectangle there, physical px
    std::vector<SettingsBinding> Bindings();           // --ini-test: builds the controls, no window
    int Shot(const std::wstring& dir, bool light);     // --settings-shot: every page as a PNG, no window
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK EditProc(HWND, UINT, WPARAM, LPARAM);

private:
    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp);
    // model
    Page& Cur() { return sub_ >= 0 ? subs_[sub_] : pages_[page_]; }          // the page (or sub-page) shown
    const Page& Cur() const { return sub_ >= 0 ? subs_[sub_] : pages_[page_]; }
    int ActivePage() const;                            // Ctl::page of what is shown
    void UpdateExpanders();                            // open or close the headers the user hasn't touched
    void UpdateSummaries();                            // the line under a card's title that tells what is set inside
    std::wstring OwnInside(int lc) const;              // the settings in a closed card that a monitor has its own value for
    void AddNew(const Page& p, int expId, std::vector<int>& out) const;   // NewInside: a page's, or only the ones in one of its cards
    int NewMark(int i) const;                          // what the mark at i says: 0 no mark, -1 new, else how many are inside
    float NewMarkWidth(int mark) const;                // with the gap before it; 0 without a mark
    void DrawNewMark(int mark, float left, float cy, bool selected);
    void Used(const std::wstring& key);                // a new setting was used: its mark goes, for good
    void AllSeen();
    void NewChanged();
    bool SharedHere(const Ctl& c) const;               // app-wide, on a page that goes by monitor, with a monitor chosen
    bool ApplyCollapse();                              // Ctl::collapsed from the headers; true if focus moved
    bool IsExpanded(int expId) const;
    void SetExpanded(int expId, bool open);            // the user's choice (chevron, keys, UI Automation)
    void OpenSub(int k, int opener);
    void CloseSub(bool focusOpener);
    int SubChevron(int lc) const;                      // the chevron opening a sub-page from lc's card, or -1
    void StartPageAnim(float dx, float dy);           // the new page's content slides in from (dx, dy) and fades in
    bool PageAnim(float& dx, float& dy, float& opacity) const;   // false when no page animation runs
    // Small movements inside the window (a switch's knob, the page marker, a list opening). They only change what
    // is drawn: values, focus, hit areas and UI Automation have their final state from the start. Their clock
    // (motion_) moves on with each painted frame, by 1/30 s at most, so the work a click causes (saving, the
    // clock's reload) comes before a movement instead of swallowing it.
    struct Glide { double t0 = 0; float from = 0, to = 0, sec = 0; };   // sec 0: at rest on `to`
    void StartGlide(Glide& g, float from, float to, float sec);   // at once when Windows' animations are off
    bool Moving(const Glide& g) const { return g.sec > 0 && motion_ - g.t0 < g.sec; }
    bool AnyMoving() const;
    float Progress(const Glide& g) const { return Moving(g) ? (float)((motion_ - g.t0) / g.sec) : 1.f; }   // 0..1, linear
    float At(const Glide& g) const;                    // the eased value now
    void TickMotion();                                 // once per painted frame
    void SyncHover();                                  // before a frame: what the mouse left fades out, what it reached fades in
    float Hover(int i) const;                          // 0..1, how lit control i is by the mouse (at once in high contrast)
    void SyncBusy();                                   // before a frame: the update button and the check it started
    void DrawBusyButton(const Ctl& c, const D2D1_RECT_F& r, float hover, bool focused);
    void GlideKnobs();                                 // after the values were read: switches that changed slide over
    bool NavMarker(float& top, float& bottom) const;   // the selected page's marker in the left pane, as shown now
    void BuildControls();
    void BuildMonitorRows();
    void BuildScopes();
    bool ReadProfiles();
    void LoadValues();
    void UpdateEnabled();
    std::wstring Effective(const Ctl& c, bool* overridden) const;
    std::wstring Display(const Ctl& c, const std::wstring& v) const;   // a value as the control would show it
    void FindOverrides(Ctl& c) const;
    void Write(int i, const std::wstring& v);
    void ResetOverride(int i);
    void WriteShowMonitor(int i, bool on);
    void Undo();
    void RestoreDefaults();
    void UseProfile(const std::wstring& name);
    void AddProfile();
    void RenameProfileTo(const std::wstring& name);
    void DeleteProfile();
    void ProfileChanged();                             // after one of these: the clock reloads, the page shows it
    void CloseRestore();                               // the question it asks first
    void ReadIni(IniDoc& d);                           // the file as it is now; its first bytes are kept for Undo
    void Saved();                                      // after a write: the clock reloads, Undo wakes
    void NotSaved();                                   // a write failed: a warning sound, and the note says why
    void SetScope(int s);
    // layout and drawing
    void Layout();
    void LayoutPage(Page& p);
    void Paint();
    void DrawFrame();                                  // one frame into rt_ (the window's target or a WIC bitmap's)
    void DrawLinkCard(int i);
    int RowOwner(const Item& it) const;                // the control whose label the row shows
    float RowHover(int lc) const;                      // 0..1, how lit the row's card is
    void DrawGroup(const Page& p, const Item& header, float dy);   // an open expander's card
    bool HasFocus() const { return shot_ || GetFocus() == hwnd; }
    std::wstring StripText(const Item& it) const;      // a row's bottom strip, "" = none
    void ResetTarget() { rt_.Reset(); hwndRt_.Reset(); brush_.Reset(); prev_.bmp.Reset(); appIcon_.Reset(); }
    void DrawPane();
    void DrawAppIcon(const D2D1_RECT_F& r);
    void SetWindowIcons();
    void DrawContent();
    void DrawCtl(int i, bool inContent);
    void DrawPopup();
    void DrawText(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, const D2D1_COLOR_F& c,
                  DWRITE_TEXT_ALIGNMENT a = DWRITE_TEXT_ALIGNMENT_LEADING, bool center = true);
    float TextWidth(const std::wstring& s, IDWriteTextFormat* f) const;
    void FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c);
    void StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& c, float px = 1);
    void DrawIcon(wchar_t kind, float x, float y, const D2D1_COLOR_F& c);   // a DrawnIcon in the 20-DIP square at x, y
    void FocusRing(const D2D1_RECT_F& r, float radius);
    D2D1_RECT_F ViewRect(int i) const;                 // the control on screen (DIPs, client)
    D2D1_RECT_F ContentRect() const;
    float ColLeft() const;                            // the page column's edges (DIPs, client)
    float ColRight() const;
    float Snap(float v) const;
    bool CreateTarget();
    void CreateFonts();
    void LoadTheme();
    // live preview (Look and Screensaver pages)
    struct PrevGeo { D2D1_RECT_F bezel{}, screen{}; UINT pw = 0, ph = 0; };   // DIPs on whole device px; the size to ask for
    int PreviewKind() const;                           // 0 none on this page, 1 the desktop clock, 2 the screensaver
    const MonitorInfo* PreviewMonitor() const;         // the scope's monitor, else the primary one, else the first
    std::wstring PreviewName() const;                  // "Primary monitor" or its name
    bool PreviewGeo(const D2D1_RECT_F& item, PrevGeo& g) const;
    const Item* PreviewItem() const;                   // the page's preview item once laid out
    bool PreviewIsDesktop() const;                     // the last picture is the desktop clock's on that monitor
    void SetFaint(bool clock, bool lines, int linesAt);   // what the host said of the opacity (SettingsPreview)
    void UpdatePreview();                              // ask the host for a new picture (WM_APP_PREVIEW)
    void CheckPreviewSize();                           // after a layout: a new size wants a new picture
    void ArmPreviewTimer();                            // the minute: the time in the picture changes
    void DrawPreview(const D2D1_RECT_F& r);            // the bezel, the picture and the caption
    // input
    void OnKey(UINT vk);
    void OnChar(wchar_t ch);
    void OnMouseDown(float x, float y, bool dbl);
    void OnMouseMove(float x, float y);
    void OnMouseUp(float x, float y);
    void OnWheel(int delta);
    int HitTest(float x, float y) const;
    void SetFocusCtl(int i, bool keyboard);
    void MoveFocus(int dir);
    void Activate(int i);                              // Space/Enter/click
    void StepSlider(int i, double steps, bool big);
    void SetSlider(int i, double v, bool commitNow);
    void SliderFromX(int i, float x);
    void CommitSlider();
    void ComboStep(int i, int dir);
    void OpenPopup(int i);
    void ClosePopup(bool accept);
    void SelectOption(int i, int opt);
    void StartEdit(int i, bool selectAll = true);
    void EndEdit(bool commit);
    void SetPage(int p);
    void ScrollTo(float y);
    void EnsureVisible(int i);
    void PickColor(int i);
    void Invalidate();
    std::vector<int> FocusOrder() const;
    void NotifyFocus();
    void NotifyValue(int i);
    // debug menu
    int PageCount() const;                             // the Debug page counts only in debug mode
    void ToggleDebug();                                // Ctrl+Shift+D
    void CopyReport(int i);
    void UseAsScreensaver(int i);                      // copies Overlook.scr, opens Screen Saver Settings

    HINSTANCE inst_;
    SettingsHost host_;
    std::wstring iniPath_;
    IniDoc doc_;                   // the file as last read
    std::vector<char> original_;   // the file as it was when the window opened (Undo changes)
    bool originalRead_ = false;    // ... once it could be read (another program may have it locked at first)
    bool iniUnread_ = false;       // Overlook.ini can't be read now: looked at again every second (TIMER_FILE)
    bool notSaved_ = false;        // the last change couldn't be written
    int fileNote_ = -1;            // the strip under the content that says so
    float fileNoteH_ = 0;          // its height, 0 while it isn't shown
    bool changed_ = false;
    // Undo changes is about the profile in use: original_ and changed_ are its own, the others' wait here.
    // left: the file as the next profile came in, to tell what General changed until this one is back.
    struct Before { std::vector<char> original; bool changed = false; std::vector<char> left; };
    std::map<std::wstring, Before> before_;
    std::wstring profile_;         // the profile in use, as last read
    std::wstring nameNote_;        // why the last name typed can't be used
    std::vector<SettingsMonitor> monitors_;
    std::vector<MonitorInfo> allMons_;
    std::vector<Scope> scopes_;
    int scope_ = 0;
    std::vector<Page> pages_;
    std::vector<Page> subs_;       // sub-pages (Weather > Effects): not in the nav, so PageCount and Ctrl+Tab ignore them
    int sub_ = -1;                 // the sub-page shown (index into subs_), -1 = none
    int subOpener_ = -1;           // the chevron that opened it: focus returns there
    int crumb_ = -1;               // the title's parent link (visible in a sub-page)
    std::set<std::wstring> new_;   // the keys marked as new (newsettings.h)
    int allSeen_ = -1;             // "Mark all as seen", at the right of the title while the page has any
    float savedScroll_ = 0;        // the parent page's scroll position
    LONGLONG animT0_ = 0;          // page animation: its start (QueryPerformanceCounter), 0 = none
    float animDx_ = 0, animDy_ = 0;   // and where the content starts from, in DIPs
    double motion_ = 0;            // the movements' clock, s (TickMotion)
    LONGLONG motionQpc_ = 0;       // the last frame's time while something moves, 0 = nothing did
    struct Knob { bool on = false; Glide slide, press; };   // slide: 0 off .. 1 on; press: 1 = held down
    std::map<int, Knob> knobs_;    // by Ctl::id
    Glide navMove_;                // the page marker: 0..1 from navTop0_/navBottom0_ to the selected page
    float navTop0_ = 0, navBottom0_ = 0;
    std::map<int, Glide> hover_;   // by control index (-100: the scroll bar): 1 = under the mouse
    int hoverWas_ = -1;            // hot_ as of the last frame
    Glide previewIn_;              // the first picture of a monitor fading in over the placeholder
    bool checking_ = false;        // an update check is running (as of LoadValues)
    bool busyOn_ = false;          // its button shows that
    bool busySpins_ = false;       // ... as a turning ring; else, with animations off, as a word
    double busySince_ = 0;         // motion_ when it started to
    Glide busy_;                   // 0 the button .. 1 the ring
    Glide popupOpen_;              // the open list: 0..1 from Popup::y0/y1 to its full height
    int page_ = 0;
    int focus_ = -1;
    bool kbdCues_ = false;         // focus rings only after the keyboard was used
    int hot_ = -1, pressed_ = -1;
    int drag_ = -1;                // slider being dragged
    bool sliderPending_ = false;
    int sliderCtl_ = -1;
    float scroll_ = 0, scrollMax_ = 0;
    bool thumbDrag_ = false; float thumbGrab_ = 0;
    // first/shown: a list taller than the window scrolls (shown items from first)
    struct Popup { int ctl = -1; int hot = -1; int sel = -1; D2D1_RECT_F rc{}; float itemH = 0; int first = 0, shown = 0;
                   float y0 = 0, y1 = 0; } popup_;   // y0, y1: the strip beside its control the list grows from
    bool debug_ = false;           // DebugMode=1: the Debug page and the DEBUG MODE footer
    int debugNav_ = -1, debugLabel_ = -1, copyLink_ = -1;
    std::wstring restoreNote_;     // what Restore default settings did, until the page changes
    std::wstring saverError_;      // the Screensaver page's note while the last copy failed
    HWND edit_ = nullptr;
    WNDPROC editBase_ = nullptr;
    int editing_ = -1;
    HFONT editFont_ = nullptr;
    HBRUSH editBrush_ = nullptr;
    std::wstring editLive_;        // DateFormat being typed: the sample under it follows
    float dpi_ = 96, scale_ = 1;
    float w_ = 0, h_ = 0;          // client, DIPs
    Theme t_{};
    bool mica_ = false;            // the Mica backdrop is on: premultiplied target, transparent page, grayscale text
    int backdropWanted_ = -1;      // the backdrop last asked of DWM (1 Mica, 0 none, -1 not yet); re-asking restarts its animation
    void ThemeChanged();           // a theme message: reload the palette and repaint at once
    bool shot_ = false;            // --settings-shot: drawing offscreen, no window
    int forceTheme_ = -1;          // --settings-shot: 0 dark, 1 light (-1: as Windows)
    std::wstring scopeName_;       // the chosen monitor's name, for "Only on ..."
    struct Preview {               // the host's last picture of the clock (pixels as asked for at that size)
        std::vector<BYTE> bits; UINT w = 0, h = 0, pitch = 0;
        int kind = 0; HMONITOR mon = nullptr;    // what it shows: Window::PreviewKind and the monitor
        std::wstring effect;                     // "Rain": an effect that is on but can't be drawn in a still picture
        bool faintClock = false, faintLines = false;   // hard to read at this opacity (SettingsPreview)
        int linesAt = 0;                         // the small lines' opacity, % of the clock's, when raised for the wallpaper
        ComPtr<ID2D1Bitmap> bmp;                 // the picture on the current target
    } prev_;
    bool previewPosted_ = false;   // a WM_APP_PREVIEW is on its way
    std::vector<int> liveNotes_;   // notes whose text just changed (UiaItemKey), announced after the layout
    ComPtr<ID2D1Factory1> d2d_;
    ComPtr<ID2D1RenderTarget> rt_;
    ComPtr<ID2D1HwndRenderTarget> hwndRt_;   // rt_ when it is the window's (for Resize)
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<ID2D1Bitmap> appIcon_;            // About's app icon, on the current target
    HICON icons_[2] = {};                    // the window's own: title bar, taskbar
    ComPtr<IDWriteFactory> dw_;
    ComPtr<IDWriteTextFormat> body_, bodyWrap_, caption_, strong_, title_, name_, icon_, iconSmall_, iconRow_, iconText_, bodyRight_, badge_;
    std::wstring family_, iconFamily_;
};

void UiaRaiseFocus(Window& w, int i);
void UiaRaiseToggle(Window& w, int i, bool on);
void UiaRaiseValue(Window& w, int i);
void UiaRaiseName(Window& w, int i, const std::wstring& was);
// Narrator reads text (e.g. "Up to date"). Each source has its own activity id, so one does not replace another.
void UiaRaiseNotice(Window& w, int i, const std::wstring& text, const wchar_t* activity = L"OverlookUpdateStatus");
bool UiaListening(Window& w);                          // a screen reader or other client is connected
// ChildrenInvalidated on a node: a page change, an expander opening, the Debug page appearing...
void UiaRaiseStructure(Window& w, UiaNode::Type type, int a = 0);   // Ctl: a = the control's index
void UiaRaiseSelected(Window& w, int i);               // a page list item became the selected one
void UiaRaiseStatus(Window& w, int i);                 // "Set for ... only" changed
void UiaRaiseEnabled(Window& w, int i, bool now);
void UiaRaisePopupFocus(Window& w);                    // the open list's hot item has the focus
void UiaRaiseItemSelected(Window& w, int i, int opt);  // a list item was chosen
void UiaRaiseExpanded(Window& w, int expId, bool open);
void UiaRaiseLive(Window& w, int item);                // a live-region note changed its text
int UiaSelfCheck(Window& w, std::wstring& report);     // --settings-shot: walks the provider tree; returns the failures found
inline int UiaItemKey(bool sub, int page, size_t item) { return ((sub ? 100 : 0) + page) * 1000 + (int)item; }   // identity of a page's item in the tree
LRESULT UiaGetObject(Window& w, WPARAM wp, LPARAM lp);
void UiaDetach(Window& w);

}   // namespace sw
