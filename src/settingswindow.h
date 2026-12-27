#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include "desktop.h"

// The settings window: the common settings, written straight into Overlook.ini (comments and
// the user's own values kept) and applied live through the clock's normal reload.

// One monitor of the Monitor= set, as the tray menu lists it.
struct SettingsMonitor {
    MonitorInfo mon;
    std::wstring id;          // the tray's id (name, or \\.\DISPLAYn when two share a name): HiddenMonitors entries
    bool trayHidden = false;  // listed in HiddenMonitors
    bool showOff = false;     // Show=0 in a [Monitor ...] section
};

// What the host gives back for the live preview: the monitor drawn at the pixel size asked for.
struct SettingsPreview {
    std::vector<BYTE> pbgra;   // premultiplied BGRA, w x h
    UINT w = 0, h = 0, pitch = 0;
    std::wstring effect;       // desktop: the weather effect that is on but can't be shown here ("Rain"), else empty
    bool faintClock = false, faintLines = false;   // desktop: the time and date, or the weather and now-playing lines, are hard to read at this opacity
    int clearClock = 0, clearLines = 0;            // desktop: the Opacity and SecondaryOpacity from which they are easy to read; 0 = none is enough
};

struct SettingsHost {
    HWND ctl = nullptr;       // gets reloadMsg after each write
    UINT reloadMsg = 0;
    std::vector<SettingsMonitor> (*monitors)() = nullptr;
    void (*checkUpdates)() = nullptr;   // General page: "Check for updates" (the result arrives as a reload)
    void (*playDigits)(bool allDigits) = nullptr;   // Debug page: plays the clocks' number change, of one digit or of all four
    // Look and Screensaver pages: the clock on mon (screensaver: as the screensaver shows it) at w x h px.
    // Called on the UI thread, never while building controls; false = nothing to show.
    bool (*preview)(HMONITOR mon, bool screensaver, UINT w, UINT h, SettingsPreview& out) = nullptr;
    void (*previewDone)() = nullptr;    // the window closed: free what the preview kept
};

void OpenSettingsWindow(HINSTANCE inst, const SettingsHost& host);   // or brings the open one forward
void SettingsWindowReloaded();   // the clock (re)loaded the ini: refresh the shown values
void SettingsWindowPreviewDirty();   // the clocks were redrawn (or the minute changed): redraw the preview
void CloseSettingsWindow();

// For --ini-test: every control bound to an ini key, as BuildControls makes it (no window is opened).
struct SettingsBinding {
    std::wstring key, defValue;
    bool appWide = false, slider = false;
    double lo = 0, hi = 0;   // a slider's range
    bool editableForMonitor = false;   // can be changed with a monitor chosen under "Settings for"
    bool editableTogglesOff = false;   // can be changed under "All monitors" with every toggle off
    bool sharedDependency = false;     // greyed by an app-wide toggle (LogPrivate by Log)
};
std::vector<SettingsBinding> SettingsWindowBindings();

// --settings-shot <folder> [--light]: every page of the window (and its monitor-scope variants) as
// PNGs at 125 % scale, offscreen, with made-up content; nothing is read from or written to the ini.
// preview: draws the Look and Screensaver pages' live preview (as SettingsHost::preview does).
int RunSettingsShot(const std::wstring& dir, bool light, bool (*preview)(HMONITOR, bool, UINT, UINT, SettingsPreview&));
