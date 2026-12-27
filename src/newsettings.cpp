#include "newsettings.h"
#include "inifile.h"
#include "settings.h"
#include "strutil.h"
#include "update.h"
#include "../res/resource.h"
#include <tuple>

namespace {

const wchar_t kSection[] = L"New settings";

// Without the pre-release part: a setting of 0.6.0 may have come with any of its betas.
std::tuple<long long, long long, long long> Numbers(const std::wstring& version) {
    Version v;
    if (!ParseVersion(version, v)) return { 0, 0, 0 };
    return { v.major, v.minor, v.patch };
}

std::wstring StatePath() { return ExeBase() + L".update.ini"; }   // (as update.cpp)

std::wstring Read(const wchar_t* key) {
    wchar_t buf[4096] = L"";
    GetPrivateProfileStringW(kSection, key, L"", buf, ARRAYSIZE(buf), StatePath().c_str());
    return buf;
}

NewSettings ReadState() {
    NewSettings s;
    s.version = Read(L"Version");
    s.from = Read(L"From");
    const std::wstring list = Read(L"Used") + L",";
    for (size_t at = 0, end; (end = list.find(L',', at)) != std::wstring::npos; at = end + 1)
        if (const KeyDef* k = FindKey(Trim(list.substr(at, end - at)))) s.used.insert(k->name);
    return s;
}

// Key by key, as the update check on its own thread writes the same file.
void WriteState(const NewSettings& s, const NewSettings& was) {
    const std::wstring path = StatePath();
    auto put = [&](const wchar_t* key, const std::wstring& v) { WritePrivateProfileStringW(kSection, key, v.c_str(), path.c_str()); };
    if (s.used != was.used) {
        std::wstring list;
        for (auto& k : s.used) list += (list.empty() ? L"" : L",") + k;
        put(L"Used", list);
    }
    if (s.from != was.from) put(L"From", s.from);
    if (s.version != was.version) put(L"Version", s.version);   // last: without it the rest is worked out again
}

std::wstring ThisVersion() { return Widen(OVERLOOK_VERSION_STR); }

}   // namespace

std::set<std::wstring> NewKeys(const NewSettings& s) {
    std::set<std::wstring> out;
    if (s.version.empty()) return out;
    size_t n = 0;
    const KeyDef* keys = SettingKeys(&n);
    for (size_t i = 0; i < n; ++i)
        if (keys[i].since && Numbers(keys[i].since) > Numbers(s.from) && !s.used.count(keys[i].name)) out.insert(keys[i].name);
    return out;
}

NewSettings AfterFirstInstall(const std::wstring& now) { return { now, now, {} }; }

NewSettings AfterUpdate(const NewSettings& was, const std::wstring& now, const IniDoc& ini) {
    NewSettings s = was;
    if (was.version.empty()) {
        s = { now, L"", {} };
        for (auto& key : NewKeys(s))
            for (auto& section : ini.Sections())
                if (ini.Has(section, key)) s.used.insert(key);
        return s;
    }
    Version a, b;
    if (!ParseVersion(was.version, a) || !ParseVersion(now, b) || CompareVersions(b, a) <= 0) return s;
    if (std::tie(b.major, b.minor) != std::tie(a.major, a.minor)) s = { now, was.version, {} };
    s.version = now;
    return s;
}

void NewSettingsFirstInstall() {
    const NewSettings was = ReadState();
    if (was.version.empty()) WriteState(AfterFirstInstall(ThisVersion()), was);
}

void NewSettingsStart() {
    IniDoc ini;
    const NewSettings was = ReadState();
    if (was.version == ThisVersion() || (!ini.Load(IniPath()) && ini.Unread())) return;   // (locked: at the next start)
    WriteState(AfterUpdate(was, ThisVersion(), ini), was);
}

bool NewDefaultsStart() {
    const wchar_t key[] = L"StrongerText";
    if (Read(key) == L"1") return false;
    // Noted first: where it can't be, nothing changes, or a later choice of an old default would be undone at every start.
    if (!WritePrivateProfileStringW(kSection, key, L"1", StatePath().c_str())) return false;
    BackupIniOnce(IniPath());
    bool changed = false;
    if (!StrongerText(IniPath(), &changed)) WritePrivateProfileStringW(kSection, key, nullptr, StatePath().c_str());   // (at the next start)
    return changed;
}

std::set<std::wstring> NewSettingKeys() { return NewKeys(ReadState()); }

void NewSettingUsed(const std::wstring& key) {
    const NewSettings was = ReadState();
    NewSettings s = was;
    s.used.insert(key);
    WriteState(s, was);
}

void NewSettingsAllSeen() {
    const NewSettings was = ReadState();
    NewSettings s = was;
    for (auto& key : NewKeys(was)) s.used.insert(key);
    WriteState(s, was);
}
