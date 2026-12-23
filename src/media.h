#pragma once
#include <windows.h>
#include <string>

// What Windows' media controls (GlobalSystemMediaTransportControls: Spotify, browsers, media
// players...) report as playing. Event-driven: no polling.

struct NowPlaying {
    bool active = false;       // there is a current media session with a title
    bool playing = false;      // its playback status is Playing
    std::wstring title, artist;
    std::wstring app;          // source app id (for the log)
    ULONGLONG statusSince = 0; // GetTickCount64() when `playing` last changed (or the track changed)
};

// Starts watching on a background thread (WinRT in its own multithreaded apartment). Posts `msg`
// to `notify` (wParam/lParam 0) whenever the current session, its track or its playback state
// changes. Returns at once (the worker connects in the background, retrying while the media
// service is slow to answer, e.g. right after logon); false only if the thread can't start.
// Start and Stop may be called again (NowPlaying switched off and on); Start while it runs does
// nothing, and starts it anew if it gave up because Windows' media controls couldn't be reached.
bool MediaWatchStart(HWND notify, UINT msg);
void MediaWatchStop();
// Waits up to ms, after Start, until MediaLatest knows what is playing: for a first picture that is right at
// once. Returns early if that can't be found out.
void MediaWaitFirst(DWORD ms);

// Which apps count, by part of their app id, comma separated ("Spotify, Apple Music"; spaces and
// case are ignored); "all" = every app, browsers and video players included. Thread-safe.
void MediaSetApps(const std::wstring& list);

// Latest snapshot (thread-safe).
bool MediaLatest(NowPlaying& out);
