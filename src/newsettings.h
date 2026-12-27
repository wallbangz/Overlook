#pragma once
#include <set>
#include <string>

class IniDoc;

// Which settings are new since the version used before, so the settings window can mark them until they have been used
// once. A setting's row in the key table (settings.cpp) says in which version it arrived: New(L"0.6.0", ...).
//
// Kept in Overlook.update.ini, not in Overlook.ini: another profile, Undo changes or Restore default settings
// don't bring a mark back.
struct NewSettings {
    std::wstring version;          // the newest version that has run here, "" = none has kept this yet
    std::wstring from;             // settings that arrived after this version are new, "" = every one with a version
    std::set<std::wstring> used;   // ... except these, used since or known already

    bool operator==(const NewSettings&) const = default;
};

// What to keep once version `now` runs. `ini`: Overlook.ini as an earlier version left it.
//   - The first run of a version that keeps this: the settings the file has already aren't new to its owner.
//   - 0.6.x to 0.7.0: what arrived after 0.6.x is new, and marks nobody cared for until then go.
//   - 0.6.0 to 0.6.1, or one beta to the next: the marks stay, and what 0.6.1 adds joins them.
//   - An older version than before changes nothing.
NewSettings AfterUpdate(const NewSettings& was, const std::wstring& now, const IniDoc& ini);
NewSettings AfterFirstInstall(const std::wstring& now);   // everything is new, so nothing is marked
std::set<std::wstring> NewKeys(const NewSettings& s);     // the keys to mark

void NewSettingsFirstInstall();   // Overlook.ini was just written for the first time (nothing if a version ran here before)
void NewSettingsStart();          // the clock starts, with Overlook.ini read
bool NewDefaultsStart();          // the same moment: StrongerText (settings.h), once per install. true: Overlook.ini changed
std::set<std::wstring> NewSettingKeys();
void NewSettingUsed(const std::wstring& key);
void NewSettingsAllSeen();
