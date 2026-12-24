#pragma once
#include <windows.h>
#include <string>
#include <vector>

struct MonitorInfo {
    HMONITOR handle = nullptr;
    RECT rc{};              // full monitor rect, physical pixels
    RECT work{};            // the same without the taskbar
    UINT dpi = 96;          // effective DPI
    bool primary = false;
    std::wstring device;    // \\.\DISPLAYn
    std::wstring name;      // friendly (EDID) name, may be empty
};

std::vector<MonitorInfo> EnumMonitors();
// Windows takes one icon and resizes it for the taskbar of every monitor. The pixels to draw a `dip` icon at: exact
// for the primary monitor, or `grid` times that when another monitor has a larger scale. A whole multiple shrinks
// back without blur when its lines sit on every `grid`th pixel, and is not enlarged on the other monitor.
int SharedIconSize(int dip, int& grid);
// spec: primary | top | bottom | left | right | <1-based index> | \\.\DISPLAYn | <friendly-name substring>
// Index into mons, or -1 if nothing matches.
int FindMonitor(const std::vector<MonitorInfo>& mons, const std::wstring& spec);
// "all", or a comma separated list of specs; duplicates dropped, in list order.
// Falls back to the primary monitor when nothing matches.
std::vector<MonitorInfo> PickMonitors(const std::wstring& spec, const std::vector<MonitorInfo>& mons);

// Where the clock window lives inside Explorer's desktop.
struct DesktopHost {
    HWND parent = nullptr;       // window we become a child of
    HWND insertAfter = nullptr;  // z-order: we go directly below this sibling (HWND_TOP if none)
    bool modern = false;         // 24H2+ layout (DefView is a child of Progman)
};
bool FindDesktopHost(DesktopHost& out);
