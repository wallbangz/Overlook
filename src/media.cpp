#include "media.h"
#include "settings.h"

#pragma warning(push)
#pragma warning(disable : 4458 4100 4189 4702 4505)
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#pragma warning(pop)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cwctype>
#include <mutex>
#include <vector>
#include <thread>

namespace wmc = winrt::Windows::Media::Control;

namespace {

std::mutex g_mu;
NowPlaying g_snap;

std::atomic<HWND> g_notify{ nullptr };   // (atomic: a worker that MediaWatchStop left behind may still read them)
std::atomic<UINT> g_msg{ 0 };
HANDLE g_stopEvt = nullptr;
HANDLE g_refreshEvt = nullptr; // set by WinRT event handlers; the worker does the actual work
HANDLE g_answeredEvt = nullptr; // a request to the media service or to an app was answered (see Answered)
HANDLE g_lookedEvt = nullptr;   // the worker has looked at what is playing (MediaWaitFirst)
std::thread g_thread;
bool g_started = false;
std::atomic<bool> g_workerAlive{ false };   // false once Worker returns, even if it was detached

// Worker-thread-only state.
wmc::GlobalSystemMediaTransportControlsSessionManager g_mgr{ nullptr };
winrt::event_token g_tokCurrent{}, g_tokSessions{};
// Every session is watched, not just Windows' "current" one: a music app paused behind a video
// that is playing in a browser is still found.
struct Watched {
    wmc::GlobalSystemMediaTransportControlsSession s{ nullptr };
    winrt::event_token props{}, playback{};
};
std::vector<Watched> g_watched;
std::atomic<bool> g_resubscribe{ true };   // the list of sessions changed

std::vector<std::wstring> g_apps;   // NowPlayingApps, squashed (empty = every app); under g_mu

std::wstring Squash(const std::wstring& v) {   // lower case, without spaces: "Apple Music" ~ "AppleMusicWin"
    std::wstring out;
    for (wchar_t ch : v) if (!iswspace(ch)) out += (wchar_t)towlower(ch);
    return out;
}

bool Allowed(const std::wstring& app) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_apps.empty()) return true;
    const std::wstring a = Squash(app);
    for (const auto& k : g_apps) if (a.find(k) != std::wstring::npos) return true;
    return false;
}

void Poke() {
    if (g_refreshEvt) SetEvent(g_refreshEvt);
}

void Unsubscribe() {
    for (auto& w : g_watched) {
        try {
            w.s.MediaPropertiesChanged(w.props);
            w.s.PlaybackInfoChanged(w.playback);
        } catch (...) {}
    }
    g_watched.clear();
}

void WatchSessions() {
    Unsubscribe();
    for (const auto& s : g_mgr.GetSessions()) {
        Watched w;
        w.s = s;
        w.props = s.MediaPropertiesChanged([](auto&&, auto&&) { Poke(); });
        w.playback = s.PlaybackInfoChanged([](auto&&, auto&&) { Poke(); });
        g_watched.push_back(std::move(w));
    }
}

// Waits up to ms for the stop event; true = stop asked for.
bool StopRequested(DWORD ms) { return WaitForSingleObject(g_stopEvt, ms) == WAIT_OBJECT_0; }

// Waits up to ms for a request's answer (op.Status() then says how it went); false = stop asked for, and the
// request is cancelled. The answer sets an event, so it is seen as soon as it comes: looking every so often
// used to add up to half a second to the first line, and 50 ms to every track change. A late answer to an
// earlier, abandoned request may set it too: the status is checked again, so that only costs a loop.
template <class Op> bool Answered(const Op& op, DWORD ms) {
    op.Completed([](auto&&, auto&&) { SetEvent(g_answeredEvt); });
    const HANDLE h[2] = { g_stopEvt, g_answeredEvt };
    const ULONGLONG deadline = GetTickCount64() + ms;
    while (op.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) break;
        if (WaitForMultipleObjects(2, h, FALSE, (DWORD)(deadline - now)) == WAIT_OBJECT_0) { op.Cancel(); return false; }
    }
    return true;
}

// How long ago a paused session last moved, in ms: that is when it was paused. An app that never says so counts
// as paused long ago.
ULONGLONG PausedForMs(const wmc::GlobalSystemMediaTransportControlsSession& s) {
    using namespace std::chrono;
    const auto line = s.GetTimelineProperties();
    if (!line) return ULLONG_MAX;
    const auto gone = winrt::clock::now() - line.LastUpdatedTime();
    return (ULONGLONG)std::max<long long>(0, duration_cast<milliseconds>(gone).count());
}

void Refresh() {
    NowPlaying n;
    const bool first = WaitForSingleObject(g_lookedEvt, 0) != WAIT_OBJECT_0;
    ULONGLONG pausedFor = 0;
    try {
        if (g_resubscribe.exchange(false)) WatchSessions();
        // Among the allowed apps: one that is playing, else a paused one; Windows' current
        // session wins a tie.
        const auto cur = g_mgr.GetCurrentSession();
        wmc::GlobalSystemMediaTransportControlsSession best{ nullptr };
        int bestScore = -1;
        bool bestPlaying = false;
        for (const auto& w : g_watched) {
            try {
                if (!Allowed(w.s.SourceAppUserModelId().c_str())) continue;
                const auto info = w.s.GetPlaybackInfo();   // (calling into an empty one would be a crash, not an exception)
                const bool playing = info && info.PlaybackStatus() ==
                                     wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
                const int score = (playing ? 2 : 0) + (w.s == cur ? 1 : 0);
                if (score > bestScore) { bestScore = score; best = w.s; bestPlaying = playing; }
            } catch (...) {}   // a session closing right now
        }
        if (best) {
            n.app = best.SourceAppUserModelId().c_str();
            n.playing = bestPlaying;
            // The app itself answers this, and .get() would wait for ever on one that hangs: the
            // watcher would freeze, and MediaWatchStop with it. Wait up to 2 s instead, and leave
            // the line as it was if the app doesn't answer; its next event asks again.
            auto op = best.TryGetMediaPropertiesAsync();
            if (!Answered(op, 2000)) return;
            if (op.Status() == winrt::Windows::Foundation::AsyncStatus::Started) {
                op.Cancel();
                Log(L"media: %s did not answer in 2 s", Private(n.app).c_str());
                return;
            }
            auto props = op.GetResults();   // throws if the request failed: handled below
            if (props) {
                n.title = props.Title().c_str();
                n.artist = props.Artist().c_str();
                if (n.artist.empty()) n.artist = props.AlbumArtist().c_str();
            }
            n.active = !n.title.empty(); // empty title (track switch in flight) hides the line
            if (first && !n.playing) pausedFor = PausedForMs(best);   // (later pauses are seen as they happen)
        }
    } catch (winrt::hresult_error const&) {
        // Session vanished mid-query etc.: treat as inactive; the next event refreshes us.
        n = NowPlaying{};
    } catch (...) {
        n = NowPlaying{};
    }
    if (StopRequested(0)) return;   // stopped meanwhile (perhaps abandoned): publish nothing

    bool changed = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_snap.active != n.active || g_snap.playing != n.playing || g_snap.title != n.title ||
            g_snap.artist != n.artist) {
            bool statusChanged = g_snap.playing != n.playing || g_snap.title != n.title ||
                                 g_snap.artist != n.artist || g_snap.statusSince == 0;
            const ULONGLONG now = GetTickCount64();
            ULONGLONG since = statusChanged ? now - std::min(now - 1, pausedFor) : g_snap.statusSince;
            g_snap = n;
            g_snap.statusSince = since;
            changed = true;
        } else {
            g_snap.app = n.app;
        }
    }
    if (changed) {
        if (n.active)
            Log(L"media: %s %s '%s - %s'", Private(n.app).c_str(), n.playing ? L"playing" : L"paused",
                Private(n.artist).c_str(), Private(n.title).c_str());
        else
            Log(L"media: nothing active (from the allowed apps)");
        if (const HWND notify = g_notify) PostMessageW(notify, g_msg, 0, 0);
    }
}

// Gets the session manager. Right after logon the media service can take a while to answer, so
// a slow or failed request is retried (2 s, 5 s, 15 s, then every minute, ten tries in all);
// a missing API (e.g. an N edition without the Media Feature Pack) is not.
bool Connect() {
    static const DWORD kRetryMs[] = { 2000, 5000, 15000 };
    for (int attempt = 0; attempt < 10; ++attempt) {
        try {
            auto op = wmc::GlobalSystemMediaTransportControlsSessionManager::RequestAsync();
            if (!Answered(op, 10000)) return false;
            if (op.Status() == winrt::Windows::Foundation::AsyncStatus::Completed && (g_mgr = op.GetResults())) {
                g_tokCurrent = g_mgr.CurrentSessionChanged([](auto&&, auto&&) { Poke(); });
                g_tokSessions = g_mgr.SessionsChanged([](auto&&, auto&&) { g_resubscribe = true; Poke(); });
                if (attempt) Log(L"media: connected on try %d", attempt + 1);
                return true;
            }
            if (op.Status() == winrt::Windows::Foundation::AsyncStatus::Started) op.Cancel();
            Log(L"media: no answer from the media service (try %d)", attempt + 1);
        } catch (winrt::hresult_error const& e) {
            const HRESULT hr = e.code().value;
            Log(L"media: unavailable (0x%08X, try %d)", static_cast<unsigned>(hr), attempt + 1);
            if (hr == REGDB_E_CLASSNOTREG || hr == E_NOTIMPL || hr == E_NOINTERFACE) return false;
        } catch (...) {
            return false;
        }
        g_mgr = nullptr;
        if (StopRequested(attempt < 3 ? kRetryMs[attempt] : 60000)) return false;
    }
    return false;
}

void Worker() {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
        Log(L"media: no WinRT apartment");
        g_workerAlive = false;
        return;
    }
    if (Connect()) {
        Refresh();
        SetEvent(g_lookedEvt);
        HANDLE h[2] = { g_stopEvt, g_refreshEvt };
        for (;;) {
            DWORD r = WaitForMultipleObjects(2, h, FALSE, INFINITE);
            if (r != WAIT_OBJECT_0 + 1) break; // stop (or failure)
            Refresh();
        }
        try {
            Unsubscribe();
            g_mgr.CurrentSessionChanged(g_tokCurrent);
            g_mgr.SessionsChanged(g_tokSessions);
        } catch (...) {}
    }
    g_mgr = nullptr;
    g_resubscribe = true;
    try { winrt::uninit_apartment(); } catch (...) {}
    g_workerAlive = false;
}

} // namespace

bool MediaWatchStart(HWND notify, UINT msg) {
    if (g_started && g_workerAlive) return true;
    MediaWatchStop();   // clears up after a worker that gave up by itself (does nothing if there was none)
    // A worker that MediaWatchStop gave up on is still stuck in a call: a second one would share
    // its state. Not now; the next settings reload or display change tries again.
    if (g_workerAlive) { Log(L"media: the previous watcher is still stuck"); return false; }
    // The events live as long as the process: a WinRT callback still in flight on another thread
    // can then never signal a closed (or reused) handle.
    if (!g_stopEvt) g_stopEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_refreshEvt) g_refreshEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr); // auto-reset
    if (!g_answeredEvt) g_answeredEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr); // auto-reset
    if (!g_lookedEvt) g_lookedEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stopEvt || !g_refreshEvt || !g_answeredEvt || !g_lookedEvt) return false;
    ResetEvent(g_stopEvt);
    ResetEvent(g_refreshEvt);
    ResetEvent(g_lookedEvt);
    g_notify = notify;
    g_msg = msg;
    g_workerAlive = true;
    try {
        g_thread = std::thread(Worker);   // connects in the background: never blocks the caller
    } catch (...) {
        g_workerAlive = false;
        return false;
    }
    g_started = true;
    return true;
}

void MediaWatchStop() {
    if (!g_started) return;
    g_started = false;
    SetEvent(g_stopEvt);
    // This runs on the UI thread, which shares input with Explorer (the clocks are children of
    // its desktop window): a join that never returns would freeze the desktop. The worker sees
    // the stop within 50 ms unless a call into the media service hangs; then it is left to
    // finish on its own. The events are never closed, so it can still wait on them safely.
    if (g_thread.joinable()) {
        if (WaitForSingleObject(g_thread.native_handle(), 1000) == WAIT_OBJECT_0) {
            g_thread.join();
        } else {
            Log(L"media: the watcher did not stop in 1 s; leaving it");
            g_thread.detach();
        }
    }
    g_notify = nullptr;
    std::lock_guard<std::mutex> lk(g_mu);
    g_snap = NowPlaying{};
}

void MediaWaitFirst(DWORD ms) {
    if (!g_started || !g_thread.joinable()) return;
    const HANDLE h[2] = { g_lookedEvt, g_thread.native_handle() };   // (the worker ends if there are no media controls)
    WaitForMultipleObjects(2, h, FALSE, ms);
}

void MediaSetApps(const std::wstring& list) {
    std::vector<std::wstring> apps;
    std::wstring cur;
    for (wchar_t ch : list + L",") {
        if (ch == L',' || ch == L';') {
            cur = Squash(cur);
            if (cur == L"all" || cur == L"*") { apps.clear(); break; }
            if (!cur.empty()) apps.push_back(cur);
            cur.clear();
        } else {
            cur += ch;
        }
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (apps == g_apps) return;
        g_apps = std::move(apps);
    }
    Poke();   // pick again with the new list
}

bool MediaLatest(NowPlaying& out) {
    std::lock_guard<std::mutex> lk(g_mu);
    out = g_snap;
    return true;
}
