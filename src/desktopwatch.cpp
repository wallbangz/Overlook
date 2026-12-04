// Keeping the clocks in their slot on the desktop: directly below the icons, above the wallpaper.
#include "app.h"

namespace app {

// ------------------------------------------------------------------ keeping our slot on the desktop

// Explorer recreates the wallpaper WorkerW when the wallpaper changes, and a new child window
// starts at the top of its siblings, i.e. above the clocks. We watch Explorer's window events
// (out of context: no DLL injection, nothing runs while the desktop is idle) and put the clocks
// back directly below the icon layer the moment anything lands above them.
HWINEVENTHOOK g_deskHook;
DWORD g_deskHookTid;

std::wstring DescribeDesktop() {   // "DefView > CLOCK1 > CLOCK2 > WorkerW" (for the log)
    std::wstring s;
    for (HWND w = GetWindow(g_clockParent, GW_CHILD); w; w = GetWindow(w, GW_HWNDNEXT)) {
        wchar_t cls[64] = L"";
        GetClassNameW(w, cls, 64);
        if (!s.empty()) s += L" > ";
        int idx = 0;
        for (size_t i = 0; i < g_clocks.size(); ++i) if (g_clocks[i]->hwnd == w) idx = (int)i + 1;
        s += idx ? L"CLOCK" + std::to_wstring(idx) : wcscmp(cls, L"SHELLDLL_DefView") == 0 ? L"DefView" : cls;
        if (!IsWindowVisible(w)) s += L"(hidden)";
    }
    return s;
}

bool InPlace() {
    for (size_t i = 0; i < g_clocks.size(); ++i) {
        const HWND above = SlotAbove(i), me = g_clocks[i]->hwnd;
        if (!me) continue;
        if (above == HWND_TOP ? GetWindow(me, GW_HWNDPREV) != nullptr : GetWindow(above, GW_HWNDNEXT) != me) return false;
    }
    return true;
}

void KeepInPlace(const wchar_t* why) {
    if (g_clocks.empty() || !g_insertAfter || InPlace()) return;
    if (g_logEnabled) Log(L"z-order: %s (%s) -> restoring", DescribeDesktop().c_str(), why);
    for (size_t i = 0; i < g_clocks.size(); ++i)
        if (g_clocks[i]->hwnd)
            SetWindowPos(g_clocks[i]->hwnd, SlotAbove(i), 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void CALLBACK DesktopEvent(HWINEVENTHOOK, DWORD ev, HWND hwnd, LONG idObject, LONG, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW || !hwnd || g_clocks.empty() || !g_clockParent) return;
    const bool sibling = !ClockFor(hwnd) && GetAncestor(hwnd, GA_PARENT) == g_clockParent;
    if (hwnd != g_clockParent && !sibling) return;
    if (sibling && (ev == EVENT_OBJECT_CREATE || ev == EVENT_OBJECT_SHOW)) {
        wchar_t cls[64] = L"";
        GetClassNameW(hwnd, cls, 64);
        if (wcscmp(cls, L"WorkerW") == 0) {   // the wallpaper layer is being replaced: re-sample soon
            Log(L"desktop: WorkerW %p %s", hwnd, ev == EVENT_OBJECT_CREATE ? L"created" : L"shown");
            if (!g_wallChangeAt) g_wallChangeAt = GetTickCount64();
            SetTimer(g_ctl, TIMER_WALLPAPER, 30, nullptr);
        }
    }
    static const wchar_t* names[] = { L"create", L"destroy", L"show", L"hide", L"reorder" };
    KeepInPlace(ev >= EVENT_OBJECT_CREATE && ev <= EVENT_OBJECT_REORDER ? names[ev - EVENT_OBJECT_CREATE] : L"?");
}

// Only the desktop window's own thread is watched: it is the one that creates the wallpaper
// WorkerW, while File Explorer windows and the taskbar (same process, other threads) generate
// a stream of unrelated events that would otherwise wake us.
void HookDesktop() {
    DWORD pid = 0;
    const DWORD tid = GetWindowThreadProcessId(g_clockParent, &pid);
    if (g_deskHook && tid == g_deskHookTid) return;
    if (g_deskHook) UnhookWinEvent(g_deskHook);
    g_deskHook = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_REORDER, nullptr, DesktopEvent, pid, tid,
                                 WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    g_deskHookTid = tid;
    Log(L"desktop hook on explorer pid %lu thread %lu: %s", pid, tid, g_deskHook ? L"ok" : L"failed");
}

void UnhookDesktop() {
    if (g_deskHook) { UnhookWinEvent(g_deskHook); g_deskHook = nullptr; }
}

}  // namespace app
