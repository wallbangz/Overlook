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

struct SettingsHost {
    HWND ctl = nullptr;       // gets reloadMsg after each write
    UINT reloadMsg = 0;
    std::vector<SettingsMonitor> (*monitors)() = nullptr;
    void (*checkUpdates)() = nullptr;   // About page: "Check for updates" (the result arrives as a reload)
};

void OpenSettingsWindow(HINSTANCE inst, const SettingsHost& host);   // or brings the open one forward
void SettingsWindowReloaded();   // the clock (re)loaded the ini: refresh the shown values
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
int RunSettingsShot(const std::wstring& dir, bool light);
