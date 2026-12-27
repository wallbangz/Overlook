#include "inifile.h"
#include "newsettings.h"
#include "settings.h"
#include "settingswindow.h"
#include "strutil.h"
#include "update.h"
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {

enum class Kind { Blank, Comment, Header, Key, Other };
struct Parsed { Kind kind = Kind::Other; std::wstring name; size_t eq = std::wstring::npos; };

bool IsWs(wchar_t c) { return iswspace(c) != 0; }

bool SameName(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}

Parsed Parse(const std::wstring& t) {
    Parsed p;
    size_t i = 0;
    while (i < t.size() && IsWs(t[i])) ++i;
    if (i == t.size()) { p.kind = Kind::Blank; return p; }
    if (t[i] == L';' || t[i] == L'#') { p.kind = Kind::Comment; return p; }
    if (t[i] == L'[') {
        const size_t close = t.find(L']', i);
        if (close == std::wstring::npos) return p;
        p.kind = Kind::Header;
        p.name = Trim(t.substr(i + 1, close - i - 1));
        return p;
    }
    const size_t eq = t.find(L'=');
    if (eq == std::wstring::npos) return p;
    p.name = Trim(t.substr(0, eq));
    if (p.name.empty()) return p;
    p.kind = Kind::Key;
    p.eq = eq;
    return p;
}

// The value of a key line, without the whitespace around it and without an inline " ;comment".
// [a, b) is where it sits in the line (a == b when it is empty). One pair of quotes (" or ') around the
// whole value is dropped, as GetPrivateProfileString does, and a " ;" inside them belongs to the value.
struct Value { size_t a, b; std::wstring text; };

Value ReadValue(const std::wstring& t, size_t eq) {
    size_t end = t.find(L" ;", eq + 1);
    if (end == std::wstring::npos) end = t.size();
    size_t a = eq + 1, b = end;
    while (a < end && IsWs(t[a])) ++a;
    while (b > a && IsWs(t[b - 1])) --b;
    if (a < b && (t[a] == L'"' || t[a] == L'\'')) {
        // The closing quote is the first one with nothing, or only a comment, after it.
        for (size_t q = t.find(t[a], a + 1); q != std::wstring::npos; q = t.find(t[a], q + 1)) {
            size_t rest = q + 1;
            while (rest < t.size() && IsWs(t[rest])) ++rest;
            const bool last = rest == t.size();
            if (!last && !(t[rest] == L';' && t[rest - 1] == L' ')) continue;
            // "a" ; comment has always kept its quotes: a date format may start and end with quoted text.
            if (last || q > end || t[a + 1] == L';') return { a, q + 1, Trim(t.substr(a + 1, q - a - 1)) };
            break;
        }
    }
    return { a, b, t.substr(a, b - a) };
}

// How to write `value` into the line `t`, over [a, b), so that it reads back the same: in quotes when it
// holds a " ;" or starts and ends with a quote ('Today is' dddd 'the' d'th'). One typed in "..." stays as it is.
std::wstring ValueToWrite(const std::wstring& t, size_t eq, size_t a, size_t b, const std::wstring& value) {
    const std::wstring want = Trim(value);
    if (want.size() >= 2 && want[0] == L'"' && want.back() == L'"') return value;
    for (const wchar_t* quote : { L"", L"\"", L"'" }) {
        const std::wstring s = quote + value + quote;
        if (ReadValue(t.substr(0, a) + s + t.substr(b), eq).text == want) return s;
    }
    return value;
}

bool IsBlankLine(const std::wstring& t) { return Parse(t).kind == Kind::Blank; }

std::wstring FromBytes(const char* p, size_t n, UINT cp, DWORD flags, bool& ok) {
    ok = true;
    if (n == 0) return std::wstring();
    const int len = MultiByteToWideChar(cp, flags, p, (int)n, nullptr, 0);
    if (len <= 0) { ok = false; return std::wstring(); }
    std::wstring w((size_t)len, L'\0');
    MultiByteToWideChar(cp, flags, p, (int)n, w.data(), len);
    return w;
}

std::vector<char> ToBytes(const std::wstring& w, UINT cp) {
    if (w.empty()) return {};
    const int len = WideCharToMultiByte(cp, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::vector<char> out((size_t)std::max(len, 0));
    if (len > 0) WideCharToMultiByte(cp, 0, w.c_str(), (int)w.size(), out.data(), len, nullptr, nullptr);
    return out;
}

// A UTF-8 file with some bytes that aren't UTF-8 (a line pasted from an ANSI file, say). Each of those
// bytes becomes a lone low surrogate, U+DC00 + the byte, which valid text never holds, so that ToUtf8
// writes the same byte back instead of a U+FFFD.
size_t Utf8Length(const unsigned char* p, size_t n) {   // of the character at p, 0 if it isn't one
    const unsigned char c = p[0];
    if (c < 0x80) return 1;
    const size_t len = c >= 0xC2 && c <= 0xDF ? 2 : (c & 0xF0) == 0xE0 ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
    if (len == 0 || len > n) return 0;
    for (size_t i = 1; i < len; ++i) if ((p[i] & 0xC0) != 0x80) return 0;
    if ((c == 0xE0 && p[1] < 0xA0) || (c == 0xED && p[1] > 0x9F) || (c == 0xF0 && p[1] < 0x90) || (c == 0xF4 && p[1] > 0x8F)) return 0;
    return len;
}

std::wstring FromBrokenUtf8(const char* p, size_t n) {
    std::wstring out;
    bool ok;
    size_t from = 0;
    for (size_t i = 0; i < n;) {
        if (const size_t len = Utf8Length(reinterpret_cast<const unsigned char*>(p) + i, n - i)) { i += len; continue; }
        out += FromBytes(p + from, i - from, CP_UTF8, 0, ok);
        out += (wchar_t)(0xDC00 + (unsigned char)p[i]);
        from = ++i;
    }
    return out + FromBytes(p + from, n - from, CP_UTF8, 0, ok);
}

std::vector<char> ToUtf8(const std::wstring& w) {
    std::vector<char> out;
    size_t from = 0;
    auto flush = [&](size_t to) {
        const std::vector<char> part = ToBytes(w.substr(from, to - from), CP_UTF8);
        out.insert(out.end(), part.begin(), part.end());
    };
    for (size_t i = 0; i < w.size(); ++i) {
        if (w[i] < 0xDC80 || w[i] > 0xDCFF || (i > 0 && IS_HIGH_SURROGATE(w[i - 1]))) continue;
        flush(i);
        out.push_back((char)(w[i] - 0xDC00));
        from = i + 1;
    }
    flush(w.size());
    return out;
}

void SwapBytes(std::vector<char>& b, size_t from) {
    for (size_t i = from; i + 1 < b.size(); i += 2) std::swap(b[i], b[i + 1]);
}

}   // namespace

std::wstring IniDoc::NewEol() const { return crlf_ ? L"\r\n" : L"\n"; }

bool IniDoc::LoadBytes(const std::vector<char>& bytes) {
    lines_.clear();
    unread_ = false;
    const unsigned char* u = reinterpret_cast<const unsigned char*>(bytes.data());
    const size_t n = bytes.size();
    std::wstring text;
    const bool le = n >= 2 && u[0] == 0xFF && u[1] == 0xFE, be = n >= 2 && u[0] == 0xFE && u[1] == 0xFF;
    // UTF-16 without a BOM: an ini starts with an ASCII character, so one of its two bytes is 0, and
    // neither UTF-8 nor ANSI text holds a 0.
    const bool noBom = n >= 2 && !le && !be && (u[0] == 0) != (u[1] == 0);
    bom_ = false;
    bigEndian_ = be || (noBom && u[0] == 0);
    if (le || be || noBom) {
        enc_ = Enc::Utf16; bom_ = !noBom;
        std::vector<char> b(bytes.begin() + (noBom ? 0 : 2), bytes.end());
        if (bigEndian_) SwapBytes(b, 0);
        text.assign(reinterpret_cast<const wchar_t*>(b.data()), b.size() / 2);   // an odd stray byte is dropped
    } else {
        bom_ = n >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF;
        const char* p = bytes.data() + (bom_ ? 3 : 0);
        const size_t len = n - (bom_ ? 3 : 0);
        bool ok;
        enc_ = Enc::Utf8;
        text = FromBytes(p, len, CP_UTF8, MB_ERR_INVALID_CHARS, ok);
        if (!ok && (bom_ || GetACP() == CP_UTF8)) text = FromBrokenUtf8(p, len);
        else if (!ok) { enc_ = Enc::Ansi; text = FromBytes(p, len, CP_ACP, 0, ok); }
    }

    size_t crlf = 0, lf = 0, start = 0;
    while (start < text.size()) {
        const size_t nl = text.find(L'\n', start);
        Line ln;
        if (nl == std::wstring::npos) {
            ln.text = text.substr(start);
            start = text.size();
        } else if (nl > start && text[nl - 1] == L'\r') {
            ln.text = text.substr(start, nl - 1 - start); ln.eol = L"\r\n"; ++crlf;
            start = nl + 1;
        } else {
            ln.text = text.substr(start, nl - start); ln.eol = L"\n"; ++lf;
            start = nl + 1;
        }
        lines_.push_back(std::move(ln));
    }
    crlf_ = crlf >= lf;   // CRLF when unknown or tied
    return true;
}

bool IniDoc::Load(const std::wstring& path, std::vector<char>* raw) {
    if (raw) raw->clear();
    std::vector<char> bytes;
    if (!ReadFileBytes(path, bytes)) {
        const DWORD e = GetLastError();
        unread_ = e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND;
        lines_.clear(); enc_ = Enc::Utf16; bom_ = true; bigEndian_ = false; crlf_ = true;
        return false;
    }
    if (raw) *raw = bytes;
    return LoadBytes(bytes);
}

std::vector<char> IniDoc::Bytes() const {
    std::wstring all;
    for (const Line& l : lines_) { all += l.text; all += l.eol; }
    std::vector<char> out;
    if (enc_ == Enc::Utf16) {
        // Without a BOM only an ASCII or Latin-1 first character tells LoadBytes what it is.
        if (bom_ || all.empty() || all[0] == 0 || all[0] > 0xFF) out = { '\xFF', '\xFE' };
        const char* p = reinterpret_cast<const char*>(all.data());
        out.insert(out.end(), p, p + all.size() * sizeof(wchar_t));
        if (bigEndian_) SwapBytes(out, 0);
        return out;
    }
    if (enc_ == Enc::Ansi && !all.empty()) {
        // An ANSI file keeps its code page, unless a value was set that the code page can't hold
        // (say a city name in another script): then the file is saved as UTF-8 with a BOM, which
        // both the clock and the settings window read, instead of losing those characters as '?'.
        BOOL lost = FALSE;
        const int len = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, all.c_str(), (int)all.size(),
                                            nullptr, 0, nullptr, &lost);
        if (len > 0 && !lost) {
            out.resize((size_t)len);
            WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, all.c_str(), (int)all.size(), out.data(), len,
                                nullptr, nullptr);
            return out;
        }
        out = { '\xEF', '\xBB', '\xBF' };
        const std::vector<char> u8 = ToBytes(all, CP_UTF8);
        out.insert(out.end(), u8.begin(), u8.end());
        return out;
    }
    if (bom_) out = { '\xEF', '\xBB', '\xBF' };
    const std::vector<char> body = ToUtf8(all);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

bool IniDoc::Save(const std::wstring& path) const { return !unread_ && WriteFileReplace(path, Bytes()); }

// Mirrors GetPrivateProfileString: only the first section of a name counts, and within it the first key.
IniDoc::Loc IniDoc::Locate(const std::wstring& section, const std::wstring& key) const {
    const std::wstring sec = Trim(section), k = Trim(key);
    Loc loc{ std::wstring::npos, std::wstring::npos, std::wstring::npos };
    int state = sec.empty() ? 1 : 0;   // 0 before, 1 inside, 2 after the first matching section
    for (size_t i = 0; i < lines_.size() && state < 2; ++i) {
        const Parsed p = Parse(lines_[i].text);
        if (p.kind == Kind::Header) {
            if (state == 1) state = 2;
            else if (SameName(p.name, sec)) { state = 1; loc.header = loc.last = i; }
        } else if (p.kind == Kind::Key && state == 1) {
            loc.last = i;
            if (loc.key == std::wstring::npos && SameName(p.name, k)) loc.key = i;
        }
    }
    return loc;
}

bool IniDoc::Get(const std::wstring& section, const std::wstring& key, std::wstring& value) const {
    const Loc loc = Locate(section, key);
    if (loc.key == std::wstring::npos) return false;
    const std::wstring& t = lines_[loc.key].text;
    value = ReadValue(t, Parse(t).eq).text;
    return true;
}

bool IniDoc::Has(const std::wstring& section, const std::wstring& key) const {
    return Locate(section, key).key != std::wstring::npos;
}

void IniDoc::Set(const std::wstring& section, const std::wstring& key, const std::wstring& value) {
    const std::wstring sec = Trim(section), k = Trim(key);
    const Loc loc = Locate(sec, k);
    if (loc.key != std::wstring::npos) {
        std::wstring& t = lines_[loc.key].text;
        const size_t eq = Parse(t).eq;
        const Value old = ReadValue(t, eq);
        t.replace(old.a, old.b - old.a, ValueToWrite(t, eq, old.a, old.b, value));
        return;
    }
    const std::wstring start = k + L"=", line = start + ValueToWrite(start, k.size(), start.size(), start.size(), value);
    if (loc.last != std::wstring::npos) {
        // After the section's last key, so the comments and blank lines before the next section stay below it.
        Line nl{ line, NewEol() };
        if (loc.last + 1 == lines_.size() && lines_[loc.last].eol.empty()) {
            lines_[loc.last].eol = NewEol();   // the file had no final newline; keep it that way
            nl.eol.clear();
        }
        lines_.insert(lines_.begin() + (ptrdiff_t)loc.last + 1, std::move(nl));
        return;
    }
    if (!lines_.empty()) {
        if (lines_.back().eol.empty()) lines_.back().eol = NewEol();
        if (!IsBlankLine(lines_.back().text)) lines_.push_back({ L"", NewEol() });
    }
    lines_.push_back({ L"[" + sec + L"]", NewEol() });
    lines_.push_back({ line, NewEol() });
}

bool IniDoc::Remove(const std::wstring& section, const std::wstring& key) {
    const Loc loc = Locate(section, key);
    if (loc.key == std::wstring::npos) return false;
    lines_.erase(lines_.begin() + (ptrdiff_t)loc.key);
    return true;
}

std::vector<std::wstring> IniDoc::Sections() const {
    std::vector<std::wstring> out;
    for (const Line& l : lines_) {
        const Parsed p = Parse(l.text);
        if (p.kind != Kind::Header) continue;
        bool seen = false;
        for (const std::wstring& s : out) if (SameName(s, p.name)) { seen = true; break; }
        if (!seen) out.push_back(p.name);
    }
    return out;
}

bool IniDoc::HasSection(const std::wstring& section) const {
    const std::wstring sec = Trim(section);
    for (const Line& l : lines_) {
        const Parsed p = Parse(l.text);
        if (p.kind == Kind::Header && SameName(p.name, sec)) return true;
    }
    return false;
}

// ---------------------------------------------------------------- files

bool ReadFileBytes(const std::wstring& path, std::vector<char>& out) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz;
    bool ok = GetFileSizeEx(h, &sz) && sz.QuadPart <= (64 << 20);   // an ini of 64 MB is not an ini
    if (ok) {
        out.resize((size_t)sz.QuadPart);
        size_t got = 0;
        while (ok && got < out.size()) {
            DWORD n = 0;
            ok = ReadFile(h, out.data() + got, (DWORD)(out.size() - got), &n, nullptr) && n > 0;
            got += n;
        }
        if (got < out.size()) ok = false;
    }
    CloseHandle(h);
    if (!ok) { out.clear(); SetLastError(ERROR_READ_FAULT); }
    return ok;
}

// Moves the finished temp file into path's place. false: GetLastError says why.
static bool PutInPlace(const std::wstring& tmp, const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (ReplaceFileW(path.c_str(), tmp.c_str(), nullptr, 0, nullptr, nullptr)) return true;
        // ReplaceFileW can fail half way: with these two errors the new file was not moved
        // into place, and with 1176 the original may already be gone. The temp file still
        // holds the full new contents, so move it in rather than deleting it.
        const DWORD e = GetLastError();
        if (e != ERROR_UNABLE_TO_MOVE_REPLACEMENT && e != ERROR_UNABLE_TO_MOVE_REPLACEMENT_2) return false;
    }
    return MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
}

// Whether e, from PutInPlace, may be gone in a moment: another program has the file open.
static bool HeldOpen(DWORD e, const std::wstring& path) {
    if (e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION || e == ERROR_UNABLE_TO_REMOVE_REPLACED) return true;
    const DWORD a = GetFileAttributesW(path.c_str());
    return e == ERROR_ACCESS_DENIED && (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_READONLY));
}

bool WriteFileReplace(const std::wstring& path, const std::vector<char>& bytes) {
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    size_t done = 0;
    while (ok && done < bytes.size()) {
        DWORD n = 0;
        ok = WriteFile(h, bytes.data() + done, (DWORD)(bytes.size() - done), &n, nullptr) && n > 0;
        done += n;
    }
    ok = ok && FlushFileBuffers(h);
    ok = CloseHandle(h) && ok;
    if (ok) {
        // A virus scanner or a search index may have opened a file that has just changed (the copy in
        // BackupIniOnce is enough), for a few milliseconds: half a second in all, then it is given up.
        ok = PutInPlace(tmp, path);
        for (const DWORD wait : { 10, 20, 40, 80, 150, 200 }) {
            if (ok || !HeldOpen(GetLastError(), path)) break;
            Sleep(wait);
            ok = PutInPlace(tmp, path);
        }
        // The old file can be gone by now (see PutInPlace): then this is the only copy of the settings. One that
        // can't be moved, as someone is reading it, can still be copied; if not even that, it stays.
        if (!ok && GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
            if (!CopyFileW(tmp.c_str(), path.c_str(), TRUE)) return false;
            DeleteFileW(tmp.c_str());
            return true;
        }
    }
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}

// CopyFileW copies the attributes too, and refuses to write over a read-only or hidden file: the copy of a read-only
// Overlook.ini would be the last one ever made.
static bool BackupIni(const std::wstring& path) {
    const std::wstring bak = path + L".bak";
    const DWORD old = GetFileAttributesW(bak.c_str());
    if (old != INVALID_FILE_ATTRIBUTES && (old & (FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN)))
        SetFileAttributesW(bak.c_str(), FILE_ATTRIBUTE_NORMAL);
    if (!CopyFileW(path.c_str(), bak.c_str(), FALSE)) return false;
    const DWORD now = GetFileAttributesW(bak.c_str());
    if (now != INVALID_FILE_ATTRIBUTES && (now & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(bak.c_str(), now & ~FILE_ATTRIBUTE_READONLY);
    return true;
}

bool BackupIniOnce(const std::wstring& path) {
    static bool done = false;
    if (done) return true;
    const bool ok = BackupIni(path);
    done = ok || GetLastError() == ERROR_FILE_NOT_FOUND;
    return ok;
}

// ---------------------------------------------------------------- self test

namespace {

struct Report {
    std::string log;
    bool ok = true;
    void Check(bool pass, const std::string& what) {
        log += (pass ? "PASS  " : "FAIL  ") + what + "\r\n";
        if (!pass) ok = false;
    }
    void Note(const std::string& what) { log += "      " + what + "\r\n"; }
};

// What Windows reads: GetPrivateProfileStringW plus an inline-comment strip and trim. The app read this
// way before it read through IniDoc, so Get agreeing with it keeps those files read as before.
bool AppRead(const std::wstring& path, const std::wstring& sec, const std::wstring& key, std::wstring& out) {
    wchar_t buf[512];
    GetPrivateProfileStringW(sec.c_str(), key.c_str(), L"\x01", buf, ARRAYSIZE(buf), path.c_str());
    std::wstring s = buf;
    if (s == L"\x01") return false;
    const size_t sc = s.find(L" ;");
    if (sc != std::wstring::npos) s.resize(sc);
    out = Trim(s);
    return true;
}

size_t LcsLen(const std::vector<std::wstring>& a, const std::vector<std::wstring>& b) {
    std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t i = 1; i <= a.size(); ++i) {
        for (size_t j = 1; j <= b.size(); ++j)
            cur[j] = a[i - 1] == b[j - 1] ? prev[j - 1] + 1 : std::max(prev[j], cur[j - 1]);
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

template <class V>
std::vector<std::wstring> Texts(const V& v) {
    std::vector<std::wstring> t;
    for (const auto& l : v) t.push_back(l.text);
    return t;
}

}   // namespace

struct IniTestAccess {
    static const auto& Lines(const IniDoc& d) { return d.lines_; }
};

namespace {

struct KeyEdit { const wchar_t* key; const wchar_t* value; };

void RunCase(Report& r, const std::string& label, const std::vector<char>& orig, const std::wstring& dir, const std::wstring& stem) {
    const std::wstring origPath = dir + L"\\" + stem + L".orig.ini";
    const std::wstring editPath = dir + L"\\" + stem + L".edit.ini";
    WriteFileReplace(origPath, orig);

    IniDoc d0, d;
    d0.LoadBytes(orig);
    d.LoadBytes(orig);
    const auto& O = IniTestAccess::Lines(d0);

    // 1. untouched round trip
    r.Check(d.Bytes() == orig, label + ": load + Bytes() is byte-identical");

    // Get agrees with GetPrivateProfileString for every key line of the original.
    {
        std::wstring sec;
        std::string bad;
        size_t checked = 0;
        for (size_t i = 0; i < O.size(); ++i) {
            const Parsed p = Parse(O[i].text);
            if (p.kind == Kind::Header) sec = p.name;
            if (p.kind != Kind::Key || sec.empty()) continue;
            std::wstring mine, theirs;
            const bool g = d.Get(sec, p.name, mine), a = AppRead(origPath, sec, p.name, theirs);
            ++checked;
            // Two readings differ on purpose: "Key= ; comment" is empty, and a " ;" inside quotes stays.
            if (g && a && ((mine.empty() && !theirs.empty() && theirs[0] == L';') || mine.find(L" ;") != std::wstring::npos)) continue;
            if (g != a || (g && mine != theirs)) bad += " line " + std::to_string(i + 1) + " key " + Narrow(p.name);
        }
        r.Check(bad.empty(), label + ": Get agrees with GetPrivateProfileString on " + std::to_string(checked) + " keys" + (bad.empty() ? "" : ", differs at:" + bad));
    }

    // 2. edits
    static const KeyEdit kExisting[] = { { L"Opacity", L"77" }, { L"Gap", L"31" }, { L"Color", L"#123456" } };
    struct Done { std::wstring key, value, orig; };
    std::vector<Done> done;
    for (const KeyEdit& e : kExisting) {
        std::wstring ov;
        if (!d.Get(L"Clock", e.key, ov)) { r.Note(label + ": SKIP [Clock] key " + Narrow(e.key) + " (not in this file)"); continue; }
        done.push_back({ e.key, e.value, ov });
    }
    for (const Done& e : done) d.Set(L"Clock", e.key, e.value);
    d.Set(L"Clock", L"TestNewKey", L"42");
    d.Set(L"Monitor test", L"Opacity", L"33");

    const bool saved = d.Save(editPath);
    r.Check(saved, label + ": Save");
    r.Check(GetFileAttributesW((editPath + L".tmp").c_str()) == INVALID_FILE_ATTRIBUTES, label + ": no .tmp left behind");

    struct Touch { std::wstring sec, key, value; };
    std::vector<Touch> touched;
    for (const Done& e : done) touched.push_back({ L"Clock", e.key, e.value });
    touched.push_back({ L"Clock", L"TestNewKey", L"42" });
    touched.push_back({ L"Monitor test", L"Opacity", L"33" });
    IniDoc d2;
    d2.Load(editPath);
    for (const Touch& t : touched) {
        std::wstring w, g, g2;
        const std::string name = label + ": [" + Narrow(t.sec) + "] " + Narrow(t.key);
        r.Check(AppRead(editPath, t.sec, t.key, w) && w == t.value, name + " reads back via GetPrivateProfileString");
        r.Check(d.Get(t.sec, t.key, g) && g == t.value && d2.Get(t.sec, t.key, g2) && g2 == t.value, name + " Get agrees");
    }

    const auto& N = IniTestAccess::Lines(d);
    const bool endsBlank = !O.empty() && IsBlankLine(O.back().text);
    const size_t inserted = 3 + (endsBlank ? 0 : 1);   // new key, header, its key, and a blank line when needed
    const size_t unmatched = N.size() - LcsLen(Texts(O), Texts(N));
    r.Check(N.size() == O.size() + inserted && unmatched == done.size() + inserted,
            label + ": diff touches only the edited lines (" + std::to_string(done.size()) + " changed, " + std::to_string(inserted) + " inserted)");

    // 3. restore
    for (const Done& e : done) d.Set(L"Clock", e.key, e.orig);
    const bool rm1 = d.Remove(L"Clock", L"TestNewKey"), rm2 = d.Remove(L"Monitor test", L"Opacity");
    r.Check(rm1 && rm2 && d.HasSection(L"Monitor test") && !d.Has(L"Clock", L"TestNewKey"), label + ": Remove deletes the key line and keeps the header");
    const auto& R = IniTestAccess::Lines(d);
    const size_t extra = endsBlank ? 1 : 2;
    bool same = R.size() == O.size() + extra;
    for (size_t i = 0; same && i < O.size(); ++i) {
        same = R[i].text == O[i].text && (R[i].eol == O[i].eol || (i + 1 == O.size() && O[i].eol.empty()));   // a missing final newline is added once
    }
    if (same) {
        if (!endsBlank) same = IsBlankLine(R[O.size()].text);
        same = same && R.back().text == L"[Monitor test]";
    }
    r.Check(same, label + ": after restore only the [Monitor test] header (and its blank line) remains");
    r.Check(d.Bytes().size() >= 2 && d.Bytes()[0] == orig[0] && d.Bytes()[1] == orig[1], label + ": encoding/BOM unchanged");
}

// ---- the key table (settings.h) against the reader and the default ini

bool SameField(const KeyDef& k, const Settings& a, const Settings& b) {
    if (k.b) return a.*k.b == b.*k.b;
    if (k.n) return a.*k.n == b.*k.n;
    if (k.s) return a.*k.s == b.*k.s;
    if (k.c) return a.*k.c == b.*k.c;
    if (k.i) return a.*k.i == b.*k.i;
    return false;
}

std::wstring Fmt(double v) {
    wchar_t buf[64];
    swprintf_s(buf, L"%g", v);
    return buf;
}

// A value that reads as something other than the default.
std::wstring AltText(const KeyDef& k) {
    const Settings d;
    if (k.specialDef) return _wcsicmp(k.specialDef, L"C") == 0 ? L"F" : _wcsicmp(k.specialDef, L"ink") == 0 ? L"colon"
                                                                       : _wcsicmp(k.specialDef, L"black") == 0 ? L"wallpaper" : L"beta";
    if (k.b) return d.*k.b ? L"0" : L"1";
    if (k.s) return L"zz test";
    if (k.c) return L"#123456";
    if (k.i) return L"6";
    for (double f : { 0.37, 0.61 }) {
        const double v = std::round((k.lo + (k.hi - k.lo) * f) * 10) / 10;
        if (v != d.*k.n) return Fmt(v);
    }
    return L"?";
}

void WriteText(const std::wstring& path, const std::wstring& text) { WriteFileReplace(path, ToBytes(text, CP_UTF8)); }

std::vector<std::wstring> SectionKeys(const IniDoc& d, const std::wstring& section) {
    std::vector<std::wstring> keys;
    std::wstring sec;
    for (const auto& l : IniTestAccess::Lines(d)) {
        const Parsed p = Parse(l.text);
        if (p.kind == Kind::Header) sec = p.name;
        else if (p.kind == Kind::Key && _wcsicmp(sec.c_str(), section.c_str()) == 0) keys.push_back(p.name);
    }
    return keys;
}

// The clamps as they were when the table was introduced: a table typo can't change one unnoticed.
struct Range { const wchar_t* key; double lo, hi; };
const Range kClampsBefore[] = {
    { L"VerticalPosition", 0, 100 }, { L"HorizontalOffset", -10000, 10000 }, { L"TimeSize", 4, 1000 },
    { L"DateSize", 4, 400 }, { L"Gap", -500, 1000 }, { L"TimeLetterSpacing", -50, 100 }, { L"DateLetterSpacing", -50, 100 },
    { L"Opacity", 0, 100 }, { L"BrightThreshold", 0, 100 }, { L"Tint", 0, 100 }, { L"ShadowOpacity", 0, 100 },
    { L"ShadowBlur", 0, 100 }, { L"ShadowOffsetY", -100, 100 }, { L"FeelsLikeDiff", 0, 50 }, { L"WindThreshold", 0, 500 },
    { L"SunHours", 0, 24 }, { L"WeatherMaxWidth", 50, 1000 }, { L"NowPlayingMaxWidth", 50, 1000 }, { L"PixelShiftRange", 1, 20 }, { L"NightOpacity", 0, 100 },
    { L"UVThreshold", 0, 20 }, { L"NowPlayingLinger", 0, 3600 }, { L"NowPlayingPausedOpacity", 0, 100 },
    { L"SecondaryOpacity", 0, 100 }, { L"WeatherSize", 4, 400 }, { L"WeatherGap", -500, 1000 }, { L"RainThreshold", 0, 100 },
    { L"WeatherEffectsOpacity", 0, 100 }, { L"WeatherEffectsLightningEvery", 6, 60 }, { L"TransitionMs", 0, 5000 },
    { L"RainHours", 1, 48 }, { L"DebugWind", -60, 60 }, { L"DebugDensity", 25, 200 }, { L"ScreensaverWallpaperDim", 0, 90 }, { L"ScreensaverDriftMinutes", 1, 60 },
};

// ---- hand-edited files that used to be read or saved wrongly

std::vector<char> Chars(const std::string& s) { return std::vector<char>(s.begin(), s.end()); }

void RunHandEditedChecks(Report& r, const std::wstring& dir) {
    // How a value is read, with comments and quotes around it.
    static const struct { const wchar_t *text, *value; } kRead[] = {
        { L"Lisbon ; home", L"Lisbon" }, { L" ; home", L"" }, { L"   ; home", L"" }, { L";home", L";home" }, { L"", L"" },
        { L"\"a ;b\"", L"a ;b" }, { L"'a ;b'", L"a ;b" }, { L"\"a ;b\" ; c", L"a ;b" }, { L"\"a ;b\"  ; \"c\"", L"a ;b" },
        { L"\"a\" ; c", L"\"a\"" }, { L"\"a\" ; \"c\"", L"\"a\"" }, { L"'a' ; it's c", L"'a'" }, { L"\"a ;b", L"\"a" }, { L"\"\"", L"" }, { L"\"", L"\"" },
        { L"\"'Hoje' dddd 'fim'\"", L"'Hoje' dddd 'fim'" }, { L"'Hoje' dddd ; c", L"'Hoje' dddd" },
    };
    for (const auto& c : kRead) {
        IniDoc d;
        std::wstring got;
        d.LoadBytes(ToBytes(std::wstring(L"[Clock]\r\nDateFormat=") + c.text + L"\r\n", CP_UTF8));
        r.Check(d.Get(L"Clock", L"DateFormat", got) && got == c.value, "read: DateFormat=" + Narrow(c.text) + " is <" + Narrow(c.value) + ">");
    }

    // Whatever is set reads back the same, over any old value, and the line keeps its comment.
    static const wchar_t* const kSet[] = {
        L"", L"Lisbon", L"a ;b", L"'Hoje' dddd 'fim'", L"'Hoje'", L";x", L" ;x", L"a\" ;b", L"it's ;b's", L"'a ;b' ;'c'", L"\"a\" b", L"\"", L"'",
    };
    static const wchar_t* const kOld[] = { L"", L"old", L" old ; note", L" ; note", L"\"old ;er\"", L"'old ;er' ; note", L"\"old\" ; note" };
    std::string bad;
    size_t checked = 0;
    for (const wchar_t* v : kSet)
        for (const wchar_t* o : kOld) {
            const std::wstring old = o, note = old.find(L"; note") != std::wstring::npos ? L" ; note" : L"";
            const std::wstring path = dir + L"\\h-set.ini";
            WriteText(path, L"[Clock]\r\nDateFormat=" + old + L"\r\nLog=1\r\n");
            IniDoc d;
            std::wstring got, line;
            const bool saved = SaveStringTo(path, L"DateFormat", v) && d.Load(path) && d.Get(L"Clock", L"DateFormat", got);
            if (IniTestAccess::Lines(d).size() == 3) line = IniTestAccess::Lines(d)[1].text;
            const Settings s = LoadSettingsFrom(path);
            ++checked;
            if (!saved || got != Trim(v) || s.dateFormat != Trim(v) || !s.log ||
                (!note.empty() && (line.size() < note.size() || line.substr(line.size() - note.size()) != note)))
                bad += " <" + Narrow(v) + "> over <" + Narrow(old) + "> gave " + Narrow(line) + ";";
        }
    r.Check(bad.empty(), "set: " + std::to_string(checked) + " changes read back the same and keep their comment" + (bad.empty() ? "" : ", wrong:" + bad));
    {
        IniDoc d;   // a new line, and a value typed in quotes
        std::wstring a, b;
        d.Set(L"Clock", L"DateFormat", L"'Hoje' dddd 'fim'");
        d.Set(L"Clock", L"WeatherCity", L"\"Porto\"");
        r.Check(d.Get(L"Clock", L"DateFormat", a) && a == L"'Hoje' dddd 'fim'" && d.Get(L"Clock", L"WeatherCity", b) && b == L"Porto",
                "set: a new line too; a value typed in \"...\" reads without them");
    }

    // UTF-16 as Notepad can also save it: big-endian, and either order without a BOM.
    const std::wstring text = L"[Clock]\r\nWeatherCity=São Paulo\r\nLog=1\r\n";
    for (int e = 0; e < 3; ++e) {
        const char* const name[] = { "utf16be", "utf16be without a BOM", "utf16le without a BOM" };
        std::vector<char> b;
        if (e == 0) b = { '\xFE', '\xFF' };
        for (wchar_t c : text) {
            const char hi = (char)(c >> 8), lo = (char)(c & 0xFF);
            b.push_back(e < 2 ? hi : lo);
            b.push_back(e < 2 ? lo : hi);
        }
        const std::wstring path = dir + L"\\h-utf16.ini";
        WriteFileReplace(path, b);
        IniDoc d;
        const bool same = d.Load(path) && d.Bytes() == b;
        const Settings s = LoadSettingsFrom(path);
        r.Check(same && s.weatherCity == L"São Paulo" && s.log, std::string(name[e]) + ": read, and round-trips");
        std::vector<char> after;
        const bool saved = SaveStringTo(path, L"Gap", L"31") && ReadFileBytes(path, after);
        const Settings s2 = LoadSettingsFrom(path);
        r.Check(saved && after.size() > b.size() && std::equal(b.begin(), b.end(), after.begin()) && s2.gap == 31 && s2.weatherCity == L"São Paulo",
                std::string(name[e]) + ": a change only appends its line (encoding kept)");
    }

    // A UTF-8 file with a BOM and bytes that aren't UTF-8: each is saved as it was.
    {
        const std::string head = "\xEF\xBB\xBF; caf\xE9 \xC3\xA9 \xF0\x9F\x98\x80 \xED\xB2\x80 \xC3";
        const std::vector<char> b = Chars(head + "\r\n[Clock]\r\nWeatherCity=S\xE3o Paulo\r\nGap=9 ; \xFF\r\n");
        IniDoc d;
        d.LoadBytes(b);
        r.Check(d.Bytes() == b, "utf8-bom with stray bytes: round-trips");
        d.Set(L"Clock", L"Gap", L"31");
        r.Check(d.Bytes() == Chars(head + "\r\n[Clock]\r\nWeatherCity=S\xE3o Paulo\r\nGap=31 ; \xFF\r\n"),
                "utf8-bom with stray bytes: a change keeps them, on its own line too");
    }
}

void RunTableChecks(Report& r, const std::wstring& dir, const std::wstring& defPath) {
    size_t n = 0;
    const KeyDef* keys = SettingKeys(&n);
    const Settings def;

    // The table itself: unique names, one field per row, no field twice.
    {
        std::string bad;
        for (size_t a = 0; a < n; ++a) {
            const KeyDef& k = keys[a];
            const int fields = !!k.b + !!k.n + !!k.s + !!k.c + !!k.i;
            if (fields != 1) bad += " " + Narrow(k.name) + "(fields)";
            if (k.type == KeyType::Num && !(k.lo < k.hi)) bad += " " + Narrow(k.name) + "(range)";
            for (size_t b = a + 1; b < n; ++b) {
                const KeyDef& o = keys[b];
                if (_wcsicmp(k.name, o.name) == 0) bad += " " + Narrow(k.name) + "(name twice)";
                if ((k.b && k.b == o.b) || (k.n && k.n == o.n) || (k.s && k.s == o.s) || (k.c && k.c == o.c) || (k.i && k.i == o.i))
                    bad += " " + Narrow(k.name) + "/" + Narrow(o.name) + "(same field)";
            }
        }
        r.Check(bad.empty(), "table: " + std::to_string(n) + " keys, unique names and fields" + (bad.empty() ? "" : ":" + bad));
    }

    // New settings (newsettings.h): every key added since 0.5.0 says in which release, and the marks come and go with updates.
    {
        std::string bad;
        size_t before = 0;
        for (size_t a = 0; a < n; ++a) {
            if (_wcsnicmp(keys[a].name, L"Debug", 5) == 0) continue;
            Version v;
            if (!keys[a].since) ++before;
            else if (!ParseVersion(keys[a].since, v) || !v.pre.empty()) bad += " " + Narrow(keys[a].name);
        }
        r.Check(bad.empty(), "new settings: each says a release, such as 0.6.0" + (bad.empty() ? "" : ":" + bad));
        r.Check(before == 76, "new settings: a key added after 0.5.0 says in which release it arrived, with New(...) in settings.cpp ("
                              + std::to_string(before) + " without, 76 came before)");

        r.Check(SaverPlace(Settings().screensaverPosition) == L"centre" && SaverPlace(L"desktop") == L"desktop" && SaverPlace(L"Top-Right") == L"top-right"
                    && SaverPlace(L"center") == L"centre" && SaverPlace(L"") == L"centre" && SaverPlace(L"left") == L"centre",
                "ScreensaverPosition: centre by default and for what it doesn't know, desktop, or a place of its own");

        auto doc = [](const wchar_t* text) { IniDoc d; d.LoadBytes(ToBytes(text, CP_UTF8)); return d; };
        const IniDoc old = doc(L"[Clock]\r\nTint=11\r\n");
        const std::set<std::wstring> in051{ L"HighLow", L"NowPlayingText", L"NowPlayingMaxWidth" };
        const std::set<std::wstring> in060{ L"WeatherEffectsStyle", L"WeatherEffectsSun", L"WeatherEffectsLightningEvery", L"Profile", L"TransitionStyle", L"ShadowStyle" };
        std::set<std::wstring> both = in051;
        both.insert(in060.begin(), in060.end());
        auto has = [](const std::set<std::wstring>& all, const std::set<std::wstring>& some) {
            return std::includes(all.begin(), all.end(), some.begin(), some.end()); };
        auto any = [](const std::set<std::wstring>& all, const std::set<std::wstring>& some) {
            return std::any_of(some.begin(), some.end(), [&](auto& k) { return all.count(k) > 0; }); };

        r.Check(NewKeys(NewSettings{}).empty(), "new settings: none before the first start has been noted");
        r.Check(!any(NewKeys(AfterFirstInstall(L"0.6.0")), both) && !any(NewKeys(AfterFirstInstall(L"0.6.0-beta.1")), both),
                "new settings: none after a first install");
        NewSettings s = AfterUpdate({}, L"0.6.0-beta.1", old);
        r.Check(has(NewKeys(s), both), "new settings: 0.5.0 to 0.6.0 marks what came with 0.5.1 and 0.6.0");
        const auto known = NewKeys(AfterUpdate({}, L"0.6.0", doc(L"[Clock]\r\nHighLow=1\r\nnowplayingtext=title\r\n[Monitor 2]\r\nWeatherEffectsStyle=paper\r\n")));
        r.Check(!known.count(L"HighLow") && !known.count(L"NowPlayingText") && !known.count(L"WeatherEffectsStyle") && known.count(L"Profile"),
                "new settings: one that Overlook.ini has already isn't new");
        s.used.insert(L"Profile");
        r.Check(AfterUpdate(s, s.version, old) == s, "new settings: the same version again changes nothing");
        NewSettings next = AfterUpdate(s, L"0.6.0", old);
        r.Check(NewKeys(next) == NewKeys(s) && next.version == L"0.6.0", "new settings: the marks stay from a beta to its release, and a used one stays away");
        next = AfterUpdate(next, L"0.6.1", old);
        r.Check(NewKeys(next) == NewKeys(s), "new settings: the marks stay from 0.6.0 to 0.6.1");
        const NewSettings later = AfterUpdate(next, L"0.7.0-beta.1", old);
        r.Check(!any(NewKeys(later), both) && later.from == L"0.6.1", "new settings: 0.7.0 starts afresh, with only its own");
        r.Check(AfterUpdate(later, L"0.6.1", old) == later, "new settings: going back to an older version changes nothing");
        r.Check(has(NewKeys(AfterUpdate(AfterFirstInstall(L"0.5.1"), L"0.7.0", old)), in060) &&
                !any(NewKeys(AfterUpdate(AfterFirstInstall(L"0.5.1"), L"0.7.0", old)), in051),
                "new settings: a release that was skipped counts too");
    }

    // The stronger text of 0.6.0 reaches files that still have the old defaults written out, and only those values.
    {
        const std::wstring p = dir + L"\\t-stronger.ini", folder = dir + L"\\t-stronger profiles";
        const std::wstring own = folder + L"\\Own.ini", old = folder + L"\\Old.ini", held = folder + L"\\Held.ini";
        auto bytes = [](const std::wstring& path) { std::vector<char> b; ReadFileBytes(path, b); return b; };
        auto is = [](const std::wstring& path, double all, double lines, double paused) {
            const Settings s = LoadSettingsFrom(path);
            return s.opacity == all && s.secondaryOpacity == lines && s.nowPlayingPausedOpacity == paused; };
        const wchar_t oldText[] = L"; mine\r\n[Clock]\r\nOpacity=80 ; a note\r\nTint=5\r\nsecondaryopacity = 70%\r\nNowPlayingPausedOpacity=50.0\r\n"
                                  L"NightOpacity=80\r\n[Monitor 2]\r\nOpacity=80\r\nSecondaryOpacity=70\r\n";
        CreateDirectoryW(folder.c_str(), nullptr);
        SetFileAttributesW(held.c_str(), FILE_ATTRIBUTE_NORMAL);   // (left by a run that was stopped)
        WriteText(p, oldText);
        WriteText(old, oldText);
        WriteText(held, oldText);
        WriteText(own, L"[Clock]\r\nOpacity=90\r\nSecondaryOpacity=75\r\nNowPlayingPausedOpacity=0\r\n");
        SetFileAttributesW(held.c_str(), FILE_ATTRIBUTE_READONLY);
        const auto ownWas = bytes(own);
        bool changed = false;
        const bool ok = StrongerText(p, &changed);
        r.Check(ok && changed && is(p, 90, 80, 60) && is(old, 90, 80, 60), "stronger text: the old defaults become the new ones, in every profile");
        const Settings s = LoadSettingsFrom(p), s2 = MonitorSettingsFrom(p, s, L"2");
        IniDoc d;
        d.Load(p);
        std::wstring night;
        r.Check(s2.opacity == 80 && s2.secondaryOpacity == 70 && s2.nowPlayingPausedOpacity == 60 && s.tint == 5
                    && d.Get(L"Clock", L"NightOpacity", night) && night == L"80", "stronger text: a monitor's own values and the other keys stay");
        r.Check(bytes(own) == ownWas, "stronger text: values someone chose stay, the file isn't written");
        r.Check(is(held, 80, 70, 50), "stronger text: a read-only profile keeps its values and holds nothing up");
        const auto was = bytes(p);
        r.Check(StrongerText(p, &changed) && !changed && bytes(p) == was, "stronger text: a second time changes nothing");
        WriteText(p, L"[Clock]\r\nOpacity=80\r\nSecondaryOpacity=55\r\n");
        r.Check(StrongerText(p, &changed) && changed && is(p, 90, 55, 60), "stronger text: key by key, a missing one has the new default anyway");
        WriteText(p, oldText);
        SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_READONLY);
        r.Check(!StrongerText(p, &changed) && !changed && is(p, 80, 70, 50), "stronger text: a read-only file is left as it is, to try again");
        for (auto& f : { p, held }) SetFileAttributesW(f.c_str(), FILE_ATTRIBUTE_NORMAL);
        for (auto& f : { p, own, old, held }) DeleteFileW(f.c_str());
        RemoveDirectoryW(folder.c_str());
    }

    // An empty file reads as Settings{}, and so does every key written as DefaultText.
    {
        const std::wstring p = dir + L"\\t-empty.ini";
        WriteText(p, L"[Clock]\r\n");
        const Settings s = LoadSettingsFrom(p);
        std::wstring all = L"[Clock]\r\n";
        for (size_t a = 0; a < n; ++a) all += std::wstring(keys[a].name) + L"=" + DefaultText(keys[a]) + L"\r\n";
        const std::wstring p2 = dir + L"\\t-defaulttext.ini";
        WriteText(p2, all);
        const Settings s2 = LoadSettingsFrom(p2);
        std::string bad, bad2;
        for (size_t a = 0; a < n; ++a) {
            if (!SameField(keys[a], s, def)) bad += " " + Narrow(keys[a].name);
            if (!SameField(keys[a], s2, def)) bad2 += " " + Narrow(keys[a].name);
        }
        r.Check(bad.empty(), "table: an empty [Clock] reads as the defaults" + (bad.empty() ? "" : ", differs:" + bad));
        r.Check(bad2.empty(), "table: DefaultText of every key reads back as the default" + (bad2.empty() ? "" : ", differs:" + bad2));
    }

    // The default ini: exactly the listed keys, each with its DefaultText, read as the defaults.
    {
        IniDoc d;
        d.Load(defPath);
        const auto inFile = SectionKeys(d, L"Clock");
        std::string missing, unknown, wrong, differs;
        for (size_t a = 0; a < n; ++a) {
            const KeyDef& k = keys[a];
            std::wstring v;
            const bool has = d.Get(L"Clock", k.name, v);
            if (k.inDefaultIni && !has) missing += " " + Narrow(k.name);
            if (!k.inDefaultIni && has) unknown += " " + Narrow(k.name) + "(unlisted)";
            if (has && v != DefaultText(k)) wrong += " " + Narrow(k.name) + "=" + Narrow(v);
        }
        for (auto& key : inFile) if (!FindKey(key)) unknown += " " + Narrow(key);
        const Settings s = LoadSettingsFrom(defPath);
        for (size_t a = 0; a < n; ++a) if (!SameField(keys[a], s, def)) differs += " " + Narrow(keys[a].name);
        r.Check(missing.empty(), "default ini: has every listed key of the table" + (missing.empty() ? "" : ", missing:" + missing));
        r.Check(unknown.empty(), "default ini: has no key the table doesn't list" + (unknown.empty() ? "" : ":" + unknown));
        r.Check(wrong.empty(), "default ini: every value is the table's default" + (wrong.empty() ? "" : ", differs:" + wrong));
        r.Check(differs.empty(), "default ini: reads as Settings{}" + (differs.empty() ? "" : ", differs:" + differs));

        // Its "except Monitor, ..." comment names exactly the app-wide keys it lists.
        std::wstring text;
        bool on = false;
        for (const auto& l : IniTestAccess::Lines(d)) {
            const size_t at = l.text.find(L"except ");
            if (!on && at != std::wstring::npos && !l.text.empty() && l.text[0] == L';') { on = true; text = l.text.substr(at + 7); }
            else if (on) text += L" " + l.text.substr(1);
            if (on && text.find(L'.') != std::wstring::npos) break;
        }
        text = text.substr(0, text.find(L'.'));
        for (size_t at; (at = text.find(L" and ")) != std::wstring::npos;) text.replace(at, 5, L",");
        std::vector<std::wstring> listed;
        for (size_t from = 0; from <= text.size();) {
            const size_t comma = text.find(L',', from);
            const std::wstring item = Trim(text.substr(from, comma == std::wstring::npos ? std::wstring::npos : comma - from));
            if (!item.empty()) listed.push_back(item);
            if (comma == std::wstring::npos) break;
            from = comma + 1;
        }
        std::string extra, absent;
        for (auto& item : listed) { const KeyDef* k = FindKey(item); if (!k || !k->appWide) extra += " " + Narrow(item); }
        for (size_t a = 0; a < n; ++a) {
            if (!keys[a].appWide || !keys[a].inDefaultIni) continue;
            bool found = false;
            for (auto& item : listed) found |= _wcsicmp(item.c_str(), keys[a].name) == 0;
            if (!found) absent += " " + Narrow(keys[a].name);
        }
        r.Check(!listed.empty() && extra.empty() && absent.empty(),
                "default ini: its per-monitor comment names the " + std::to_string(listed.size()) + " app-wide keys" +
                (extra.empty() ? "" : ", not app-wide:" + extra) + (absent.empty() ? "" : ", missing:" + absent));
    }

    // Each key fills its own field and no other.
    {
        std::string bad;
        const std::wstring p = dir + L"\\t-one.ini";
        for (size_t a = 0; a < n; ++a) {
            WriteText(p, L"[Clock]\r\n" + std::wstring(keys[a].name) + L"=" + AltText(keys[a]) + L"\r\n");
            const Settings s = LoadSettingsFrom(p);
            if (SameField(keys[a], s, def)) bad += " " + Narrow(keys[a].name) + "(unread)";
            for (size_t b = 0; b < n; ++b)
                if (b != a && !SameField(keys[b], s, def) &&
                    !(_wcsicmp(keys[a].name, L"WeatherMaxWidth") == 0 && _wcsicmp(keys[b].name, L"NowPlayingMaxWidth") == 0)) bad += " " + Narrow(keys[a].name) + "->" + Narrow(keys[b].name);
        }
        r.Check(bad.empty(), "table: each key changes its own field only" + (bad.empty() ? "" : ":" + bad));
    }

    // [Monitor x] overrides exactly the keys that aren't app-wide.
    {
        std::wstring text = L"[Clock]\r\n[Monitor t]\r\n";
        for (size_t a = 0; a < n; ++a) text += std::wstring(keys[a].name) + L"=" + AltText(keys[a]) + L"\r\n";
        const std::wstring p = dir + L"\\t-monitor.ini";
        WriteText(p, text);
        const Settings base = LoadSettingsFrom(p);
        const Settings m = MonitorSettingsFrom(p, base, L"t");
        std::string bad;
        size_t per = 0;
        for (size_t a = 0; a < n; ++a) {
            const bool changed = !SameField(keys[a], m, base);
            if (changed == keys[a].appWide) bad += " " + Narrow(keys[a].name);
            per += !keys[a].appWide;
        }
        r.Check(bad.empty(), "table: [Monitor ...] overrides the " + std::to_string(per) + " per-monitor keys and no app-wide one" +
                (bad.empty() ? "" : ", wrong:" + bad));
    }

    // Clamps: as before the table, and applied at both ends.
    {
        std::string bad;
        std::wstring lo = L"[Clock]\r\n", hi = L"[Clock]\r\n";
        for (size_t a = 0; a < n; ++a) {
            const KeyDef& k = keys[a];
            if (!k.n) continue;
            const Range* was = nullptr;
            for (const Range& c : kClampsBefore) if (_wcsicmp(c.key, k.name) == 0) was = &c;
            if (!was || was->lo != k.lo || was->hi != k.hi) bad += " " + Narrow(k.name) + "(range changed)";
            lo += std::wstring(k.name) + L"=-1e9\r\n";
            hi += std::wstring(k.name) + L"=1e9\r\n";
        }
        for (const Range& c : kClampsBefore) { const KeyDef* k = FindKey(c.key); if (!k || !k->n) bad += " " + Narrow(c.key) + "(gone)"; }
        const std::wstring pl = dir + L"\\t-low.ini", ph = dir + L"\\t-high.ini";
        WriteText(pl, lo);
        WriteText(ph, hi);
        const Settings sl = LoadSettingsFrom(pl), sh = LoadSettingsFrom(ph);
        for (size_t a = 0; a < n; ++a) {
            const KeyDef& k = keys[a];
            if (k.n && (sl.*k.n != k.lo || sh.*k.n != k.hi)) bad += " " + Narrow(k.name) + "(not clamped)";
        }
        r.Check(bad.empty(), "table: " + std::to_string(ARRAYSIZE(kClampsBefore)) + " number ranges as before, clamped at both ends" +
                (bad.empty() ? "" : ":" + bad));
    }

    // The settings window binds only known keys, with the table's default and app-wide flag, and its
    // sliders stay within the clamps (they may be narrower).
    {
        const std::vector<SettingsBinding> ui = SettingsWindowBindings();
        std::string bad;
        for (const SettingsBinding& b : ui) {
            const KeyDef* k = FindKey(b.key);
            if (!k) { bad += " " + Narrow(b.key) + "(unknown)"; continue; }
            if (b.defValue != DefaultText(*k)) bad += " " + Narrow(b.key) + "(default " + Narrow(b.defValue) + ")";
            if (b.appWide != k->appWide) bad += " " + Narrow(b.key) + "(app-wide)";
            if (b.slider && (!k->n || b.lo < k->lo || b.hi > k->hi)) bad += " " + Narrow(b.key) + "(range)";
        }
        r.Check(!ui.empty() && bad.empty(), "settings window: " + std::to_string(ui.size()) +
                " controls bound to known keys, with the table's defaults, app-wide flags and ranges" + (bad.empty() ? "" : ":" + bad));

        // With a monitor chosen under "Settings for", app-wide settings (weather city, now-playing apps,
        // the log...) can still be changed: they are written to [Clock] (#1).
        std::string locked;
        size_t app = 0;
        for (const SettingsBinding& b : ui) {
            app += b.appWide;
            if (!b.editableForMonitor) locked += " " + Narrow(b.key) + (b.appWide ? "(app-wide)" : "");
            // ...and an app-wide one isn't greyed by a per-monitor toggle that is off (a monitor may turn it on).
            else if (b.appWide && !b.sharedDependency && !b.editableTogglesOff) locked += " " + Narrow(b.key) + "(app-wide, toggle off)";
        }
        r.Check(app > 0 && locked.empty(), "settings window: every control, including the " + std::to_string(app) +
                " app-wide ones, can be changed with a monitor chosen" + (locked.empty() ? "" : ", greyed:" + locked));
    }

    // Overlook.scr: made on request, left alone while it matches, refreshed when the exe changes, and a
    // failed copy (the file held open) is reported without touching it.
    {
        const std::wstring exe = dir + L"\\t-saver.exe", scr = dir + L"\\t-saver.scr";
        DeleteFileW(scr.c_str());
        WriteText(exe, L"first build");
        DWORD err = 0;
        const SaverSync none = SyncSaverCopy(exe, scr, false, &err);
        const bool absent = GetFileAttributesW(scr.c_str()) == INVALID_FILE_ATTRIBUTES;
        const SaverSync made = SyncSaverCopy(exe, scr, true, &err);
        const SaverSync same = SyncSaverCopy(exe, scr, true, &err);
        WriteText(exe, L"second build, longer");
        const SaverSync newer = SyncSaverCopy(exe, scr, false, &err);
        HANDLE hold = CreateFileW(scr.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        WriteText(exe, L"third build, longer still");
        const SaverSync busy = SyncSaverCopy(exe, scr, false, &err);
        if (hold != INVALID_HANDLE_VALUE) CloseHandle(hold);
        r.Check(none == SaverSync::Current && absent && made == SaverSync::Copied && same == SaverSync::Current &&
                newer == SaverSync::Copied && busy == SaverSync::Failed && err != 0,
                "screensaver copy: not made unasked, made on request, kept while it matches, refreshed, a busy file fails");
        DeleteFileW(exe.c_str());
        DeleteFileW(scr.c_str());
        // It sits with the settings, so the screensaver reads the same Overlook.ini wherever the exe is.
        const std::wstring ini = IniPath(), saver = SaverPath();
        r.Check(ini.size() > 4 && saver.size() > 4 && ini.substr(0, ini.size() - 4) == saver.substr(0, saver.size() - 4),
                "screensaver copy: goes in the settings folder, under the settings' name");
    }

    // The now-playing line's width is WeatherMaxWidth's, as up to 0.5.0, until NowPlayingMaxWidth is set.
    {
        const std::wstring p = dir + L"\\t-width.ini";
        auto widths = [&](const wchar_t* clock, const wchar_t* mon) {
            WriteText(p, std::wstring(L"[Clock]\r\n") + clock + L"[Monitor 1]\r\n" + mon);
            const Settings s = LoadSettingsFrom(p), m = MonitorSettingsFrom(p, s, L"1");
            return std::vector<double>{ s.nowPlayingMaxWidth, m.nowPlayingMaxWidth, s.weatherMaxWidth, m.weatherMaxWidth };
        };
        using V = std::vector<double>;
        r.Check(widths(L"WeatherMaxWidth=200\r\n", L"") == V{ 200, 200, 200, 200 } &&
                widths(L"", L"WeatherMaxWidth=1.8\r\n") == V{ 150, 180, 150, 180 } &&
                widths(L"NowPlayingMaxWidth=300\r\n", L"WeatherMaxWidth=100\r\n") == V{ 300, 300, 150, 100 } &&
                widths(L"WeatherMaxWidth=200\r\nNowPlayingMaxWidth=150\r\n", L"NowPlayingMaxWidth=400\r\n") == V{ 150, 400, 200, 200 },
                "now playing: its width follows WeatherMaxWidth until NowPlayingMaxWidth is set");
    }

    // The tray menu's way back from a forced effect: gone from [Clock] and from every monitor, nothing else touched.
    {
        const std::wstring p = dir + L"\\t-forced.ini";
        WriteText(p, L"[Clock]\r\nWeatherEffects=1\r\nWeatherEffectsForce=rain ; note\r\nTimeSize=150\r\n"
                     L"[Monitor 1]\r\nWeatherEffectsForce=snow\r\nTint=20\r\n[Monitor 2]\r\nWeatherEffectsForce=\r\n");
        const Settings was = LoadSettingsFrom(p), was1 = MonitorSettingsFrom(p, was, L"1");
        const bool saved = ClearForcedEffects(p);
        const Settings s = LoadSettingsFrom(p), s1 = MonitorSettingsFrom(p, s, L"1"), s2 = MonitorSettingsFrom(p, s, L"2");
        r.Check(was.weatherEffectsForce == L"rain" && was1.weatherEffectsForce == L"snow" && saved && s.weatherEffectsForce.empty() &&
                s1.weatherEffectsForce.empty() && s2.weatherEffectsForce.empty() && s.weatherEffects && s.timeSize == 150 && s1.tint == 20,
                "forced effect: the tray menu clears it everywhere and leaves the rest");
        r.Check(!ClearForcedEffects(dir + L"\\t-no-such-file.ini"), "forced effect: no file, nothing written");
    }

    // Colour: the clock's reader also takes what wcstoul takes in six characters (0x0FFF, +FFFFF);
    // the settings window shows those as invalid. Kept as it is, so no file reads differently.
    {
        const std::wstring p = dir + L"\\t-color.ini";
        WriteText(p, L"[Clock]\r\nColor=0x0FFF\r\nDarkColor=+FFFFF\r\n");
        const Settings s = LoadSettingsFrom(p);
        r.Check(s.color == RGB(0x00, 0x0F, 0xFF) && s.darkColor == RGB(0x0F, 0xFF, 0xFF),
                "colour: Color=0x0FFF and DarkColor=+FFFFF read as before (#000FFF, #0FFFFF)");
    }

    // Profiles: the file is the one in use, the others are in a folder beside it.
    {
        const std::wstring p = dir + L"\\t-prof.ini", folder = dir + L"\\t-prof profiles";
        auto text = [&](const std::wstring& path) {
            std::vector<char> b;
            ReadFileBytes(path, b);
            return b;
        };
        auto get = [&](const wchar_t* sec, const wchar_t* key) {
            IniDoc d;
            d.Load(p);
            std::wstring v = L"(none)";
            d.Get(sec, key, v);
            return v;
        };
        auto inUse = [&] { IniDoc d; d.Load(p); return ProfileInUse(d, p); };
        auto list = [&] { std::wstring all; for (auto& name : ListProfiles(p, inUse())) all += name + L"|"; return all; };
        for (auto* name : { L"Default", L"Default 2", L"Evening", L"Night 2", L"Night 10" }) DeleteFileW((folder + L"\\" + name + L".ini").c_str());

        WriteText(p, L"; mine\r\n[Clock]\r\nTint=5 ; a little\r\nHideClocks=1\r\nWeatherCity=Oslo\r\nMyKey=a\r\n[Monitor 2]\r\nTint=9\r\n");
        const auto first = text(p);
        r.Check(inUse() == L"Default" && list() == L"Default|", "profiles: a file without a Profile key is the profile Default");
        r.Check(NewProfile(p, L"Evening") && inUse() == L"Evening" && get(L"Clock", L"Tint") == L"5" && get(L"Monitor 2", L"Tint") == L"9" &&
                text(folder + L"\\Default.ini") == first, "profiles: a new one is a copy, and the one before is kept as it was");
        r.Check(!NewProfile(p, L"default") && !NewProfile(p, L"EVENING"), "profiles: a name in use can't be given again");
        {
            IniDoc d;
            d.Load(p);
            d.Set(L"Clock", L"Tint", L"70");
            d.Set(L"Clock", L"WeatherCity", L"Porto");
            d.Set(L"Clock", L"StartWithWindows", L"1");
            d.Remove(L"Clock", L"HideClocks");
            d.Save(p);
        }
        const auto evening = text(p);
        r.Check(SwitchProfile(p, L"Default") && inUse() == L"Default" && get(L"Clock", L"Tint") == L"5" && get(L"Clock", L"WeatherCity") == L"Oslo" &&
                get(L"Clock", L"MyKey") == L"a" && get(L"Monitor 2", L"Tint") == L"9", "profiles: switching brings the other's settings back");
        r.Check(get(L"Clock", L"StartWithWindows") == L"1" && get(L"Clock", L"HideClocks") == L"(none)", "profiles: General's settings stay when switching");
        r.Check(text(folder + L"\\Evening.ini") == evening, "profiles: the one switched away from is kept byte for byte");
        r.Check(!ProfileHasFile(p, L"Default"), "profiles: the one in use has no file in the folder");
        {
            const auto now = text(p);
            const std::wstring all(reinterpret_cast<const wchar_t*>(now.data()), now.size() / sizeof(wchar_t));
            const std::string narrow(now.begin(), now.end());
            r.Check((all.find(L"; a little") != std::wstring::npos && all.find(L"; mine") != std::wstring::npos) ||
                    (narrow.find("; a little") != std::string::npos && narrow.find("; mine") != std::string::npos), "profiles: comments survive");
        }
        const auto before = text(p);
        r.Check(!SwitchProfile(p, L"Nowhere") && !SwitchProfile(p, L"..\\t-prof") && text(p) == before, "profiles: a missing or bad name changes nothing");
        {
            HANDLE h = CreateFileW((folder + L"\\Evening.ini").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);   // locked
            const bool sw = SwitchProfile(p, L"Evening");
            CloseHandle(h);
            r.Check(!sw && text(p) == before, "profiles: one that can't be read changes nothing");
        }
        {
            HANDLE h = CreateFileW((folder + L"\\Default.ini.tmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr);
            const bool sw = SwitchProfile(p, L"Evening");
            CloseHandle(h);
            r.Check(!sw && text(p) == before, "profiles: no switch when the one in use can't be kept");
        }
        {   // another program has Overlook.ini open: it can be read, but not replaced
            const auto were = list();
            HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            const bool done = SwitchProfile(p, L"Evening") || SwitchProfile(p, L"Evening") || NewProfile(p, L"Night 2") || NewProfile(p, L"Night 2");
            CloseHandle(h);
            r.Check(!done && text(p) == before && list() == were && inUse() == L"Default" && !ProfileHasFile(p, L"Default"),
                    "profiles: tries that fail leave no extra ones behind");
        }
        r.Check(RenameProfile(p, L"Night 10") && inUse() == L"Night 10" && list() == L"Evening|Night 10|", "profiles: renaming leaves no second one behind");
        r.Check(!RenameProfile(p, L"evening") && inUse() == L"Night 10", "profiles: renaming can't take another's name");
        r.Check(NewProfile(p, L"Night 2") && list() == L"Evening|Night 2|Night 10|", "profiles: listed in order, numbers as numbers");
        r.Check(FreeProfileName(p, inUse(), L"Night", 2) == L"Night 3" && FreeProfileName(p, inUse(), L"Day", 1) == L"Day", "profiles: a free name is found");
        std::string bad;
        for (auto* name : { L"", L" a", L"a ", L"a.", L"a/b", L"a\\b", L"..", L"a:b", L"a;b", L"nul", L"COM1", L"Con.x", L"a\tb",
                         L"12345678901234567890123456789012345678901" }) if (ValidProfileName(name)) bad += " " + Narrow(name);
        for (auto* name : { L"Work", L"Évening = 2", L"a.b", L"[x]", L"Console", L"#1", L"It's & co" }) {
            WriteText(p, L"[Clock]\r\nTint=5\r\n");
            if (!ValidProfileName(name) || !RenameProfile(p, name) || inUse() != name) bad += " good:" + Narrow(name);
        }
        r.Check(bad.empty(), "profiles: names" + (bad.empty() ? "" : ", wrong:" + bad));
        WriteText(p, L"[Clock]\r\nProfile=..\\..\\x\r\n");
        r.Check(inUse() == L"Default", "profiles: a hand-edited name can't lead out of the folder");
        {   // an ini from before there were profiles, put back over a named one
            for (auto* name : { L"Default", L"Default 2", L"Evening", L"Night 2", L"Night 10" }) DeleteFileW((folder + L"\\" + name + L".ini").c_str());
            WriteText(folder + L"\\Default.ini", L"[Clock]\r\nTint=1\r\n");
            WriteText(folder + L"\\Evening.ini", L"[Clock]\r\nTint=2\r\n");
            const auto stored = text(folder + L"\\Default.ini");
            WriteText(p, L"[Clock]\r\nTint=3\r\n");
            const bool named = inUse() == L"Default 2" && list() == L"Default|Default 2|Evening|";
            const bool sw = SwitchProfile(p, L"Evening") && list() == L"Default|Default 2|Evening|" && get(L"Clock", L"Tint") == L"2";
            r.Check(named && sw && text(folder + L"\\Default.ini") == stored, "profiles: a file without a name doesn't replace the Default in the folder");
        }
        {   // the name of one in the folder typed into the file, or an older copy with that name put back
            const auto stored = text(folder + L"\\Default 2.ini");
            WriteText(p, L"[Clock]\r\nProfile=Default 2\r\nTint=4\r\n");
            const bool named = inUse() == L"Default 2 2" && list() == L"Default|Default 2|Default 2 2|";
            const bool sw = SwitchProfile(p, L"Default") && list() == L"Default|Default 2|Default 2 2|" && get(L"Clock", L"Tint") == L"1";
            r.Check(named && sw && text(folder + L"\\Default 2.ini") == stored, "profiles: a file with the name of one in the folder doesn't replace it");
            r.Check(SwitchProfile(p, L"Default 2 2") && inUse() == L"Default 2 2" && get(L"Clock", L"Tint") == L"4", "profiles: and it can be switched back to");
            SwitchProfile(p, L"Default");
            DeleteFileW((folder + L"\\Default 2 2.ini").c_str());
        }
        {
            const std::wstring longest = L"1234567890123456789012345678901234567 90";
            const std::wstring next = FreeProfileName(p, longest, longest, 2);
            r.Check(ValidProfileName(longest) && next == L"1234567890123456789012345678901234567 2" && ValidProfileName(next),
                    "profiles: a number still fits after the longest name");
        }
        {
            IniDoc was, now, to;
            WriteText(p, L"[Clock]\r\nTint=1\r\nLog=1\r\nCheckForUpdates=1\r\nTrayIcon=1\r\n");
            was.Load(p);
            WriteText(p, L"[Clock]\r\nTint=2\r\nLog=1\r\nCheckForUpdates=0\r\nStartWithWindows=1\r\n");
            now.Load(p);
            WriteText(p, L"[Clock]\r\nTint=3\r\nLog=0\r\nCheckForUpdates=1\r\nTrayIcon=1\r\n");
            to.Load(p);
            CopyGeneral(now, to, &was);
            to.Save(p);
            r.Check(get(L"Clock", L"Tint") == L"3" && get(L"Clock", L"Log") == L"0" && get(L"Clock", L"CheckForUpdates") == L"0" &&
                    get(L"Clock", L"StartWithWindows") == L"1" && get(L"Clock", L"TrayIcon") == L"(none)", "profiles: only what General changed since is taken over");
        }
        std::string unknown;   // (a renamed key would silently stop staying)
        for (auto* k : { L"Monitor", L"StartWithWindows", L"TrayIcon", L"CheckForUpdates", L"UpdateChannel", L"HideClocks", L"HiddenMonitors", L"Log", L"LogPrivate" })
            if (const KeyDef* d = FindKey(k); !d || !d->appWide) unknown += " " + Narrow(k);
        r.Check(unknown.empty(), "profiles: the keys that stay are app-wide keys" + (unknown.empty() ? "" : ", not:" + unknown));
        for (auto* name : { L"Default", L"Default 2", L"Evening", L"Night 2", L"Night 10" }) DeleteFileW((folder + L"\\" + name + L".ini").c_str());
        RemoveDirectoryW(folder.c_str());
    }

    // Restore default settings: the file a first install writes, the old one kept beside it, and nothing done twice.
    {
        const std::wstring p = dir + L"\\t-restore.ini", fresh = dir + L"\\t-restore-fresh.ini";
        DeleteFileW(fresh.c_str());
        WriteDefaultIni(fresh);
        WriteText(p, L"[Clock]\r\nWeatherCity=Oslo\r\nStartWithWindows=1\r\n[Monitor 2]\r\nTint=5\r\n");
        std::vector<char> before, want, got, kept;
        ReadFileBytes(p, before);
        ReadFileBytes(fresh, want);
        std::wstring copy, again;
        const bool done = RestoreDefaultIni(p, copy);
        ReadFileBytes(p, got);
        const std::wstring keptPath = dir + L"\\t-restore profiles\\" + copy + L".ini";
        if (!copy.empty()) ReadFileBytes(keptPath, kept);
        r.Check(done && !want.empty() && got == want, "restore: the file is the one a first install writes");
        IniDoc bd;
        bd.LoadBytes(before);
        bd.Set(L"Clock", L"Profile", L"Before restore");
        r.Check(!copy.empty() && kept == bd.Bytes(), "restore: the settings from before are kept as a profile");
        r.Check(RestoreDefaultIni(p, again) && again.empty(), "restore: a file that is the default already is left alone, without a profile");
        r.Check(copy == L"Before restore", "restore: that profile is called Before restore");
        WriteText(p, L"[Clock]\r\nProfile=Evening\r\nTint=5\r\n");
        const bool named = RestoreDefaultIni(p, copy);
        IniDoc nd;
        nd.Load(p);
        std::wstring tint;
        nd.Get(L"Clock", L"Tint", tint);
        r.Check(named && ProfileInUse(nd, p) == L"Evening" && tint == DefaultText(*FindKey(L"Tint")) && copy == L"Before restore 2",
                "restore: the profile in use keeps its name, and an earlier Before restore is kept too");
        DeleteFileW(keptPath.c_str());
        DeleteFileW((dir + L"\\t-restore profiles\\Before restore 2.ini").c_str());
        RemoveDirectoryW((dir + L"\\t-restore profiles").c_str());
        WriteText(p, L"[Clock]\r\nWeatherCity=Oslo\r\n");
        ReadFileBytes(p, before);
        HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);   // another program has it
        const bool locked = !RestoreDefaultIni(p, again) && again.empty();
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        ReadFileBytes(p, got);
        r.Check(locked && got == before, "restore: a locked file is refused and stays as it was");
    }
}

}   // namespace

int RunIniTest(const std::wstring& dir) {
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    Report r;

    // (a) the default ini
    const std::wstring defPath = dir + L"\\default.ini";
    DeleteFileW(defPath.c_str());
    WriteDefaultIni(defPath);
    std::vector<char> bytes;
    if (ReadFileBytes(defPath, bytes)) RunCase(r, "default", bytes, dir, L"a-default");
    else r.Check(false, "default: could not write default.ini");

    // (b) the user's own ini, if there is one (values are never printed)
    if (ReadFileBytes(IniPath(), bytes)) RunCase(r, "user", bytes, dir, L"b-user");
    else r.Note("user: no Overlook.ini in the settings folder, skipped");

    // (c) a hand-made tricky file: UTF-8 without BOM, LF, no final newline
    std::wstring tricky =
        L"; tricky test file °C é\n"
        L"Stray=before any section\n"
        L"[Clock]\n"
        L"Opacity=80 ; my value\n"
        L"opacity=55\n"
        L"  Gap = 25  \n"
        L"Color=#FFFFFF   ; spaced comment\n"
        L"Quoted=\"hello world\"\n"
        L"Single='x'\n"
        L"QuotedComment=\"a\" ; c\n"
        L"EmptyComment= ; c\n"
        L"Url=http://x/y;z\n"
        L"TimeSize=145\n"
        L"; trailing comment of clock\n"
        L"\n"
        L"[ Monitor primary ]\n"
        L"Opacity=60\n"
        L"[Clock]\n"
        L"OnlyInSecond=9\n"
        L"TimeSize=200\n"
        L"[Monitor primary]\n"
        L"Opacity=99";
    {
        std::vector<char> u8 = ToBytes(tricky, CP_UTF8);
        RunCase(r, "utf8-lf", u8, dir, L"c-utf8-lf");

        // (d) the same as UTF-16LE with BOM and alternating CRLF / LF
        std::wstring mixed;
        bool crlf = true;
        for (wchar_t c : tricky) {
            if (c == L'\n') { if (crlf) mixed += L'\r'; crlf = !crlf; }
            mixed += c;
        }
        std::vector<char> u16 = { '\xFF', '\xFE' };
        const char* p = reinterpret_cast<const char*>(mixed.data());
        u16.insert(u16.end(), p, p + mixed.size() * sizeof(wchar_t));
        RunCase(r, "utf16-mixed", u16, dir, L"d-utf16-mixed");

        // extras: ANSI fallback (invalid UTF-8) and UTF-8 with BOM must also round-trip
        std::vector<char> ansi = { '[', 'C', 'l', 'o', 'c', 'k', ']', '\r', '\n', 'W', '=', '\xE9', '\r', '\n' };
        IniDoc a; a.LoadBytes(ansi);
        r.Check(a.Bytes() == ansi, "ansi: invalid UTF-8 falls back to the ANSI code page and round-trips");
        if (GetACP() != CP_UTF8) {
            IniDoc a2; a2.LoadBytes(ansi);
            a2.Set(L"Clock", L"City", L"\x6771\x4EAC \x0391\x03B8\x03AE\x03BD\x03B1");   // CJK + Greek
            const std::vector<char> ab = a2.Bytes();
            IniDoc a3; a3.LoadBytes(ab);
            std::wstring city, w0, w3;
            a.Get(L"Clock", L"W", w0);
            r.Check(ab.size() > 3 && (unsigned char)ab[0] == 0xEF && (unsigned char)ab[1] == 0xBB && (unsigned char)ab[2] == 0xBF
                        && a3.Get(L"Clock", L"City", city) && city == L"\x6771\x4EAC \x0391\x03B8\x03AE\x03BD\x03B1"
                        && a3.Get(L"Clock", L"W", w3) && w3 == w0,
                    "ansi: a value the code page can't hold saves as UTF-8 with BOM, nothing lost");
        }
        std::vector<char> bom8 = { '\xEF', '\xBB', '\xBF' };
        bom8.insert(bom8.end(), u8.begin(), u8.end());
        IniDoc b; b.LoadBytes(bom8);
        r.Check(b.Bytes() == bom8, "utf8-bom: round-trips");
        IniDoc e;
        r.Check(!e.Load(dir + L"\\does-not-exist.ini") && e.Bytes() == std::vector<char>({ '\xFF', '\xFE' }), "missing file: Load fails, empty doc");
        e.Set(L"Clock", L"A", L"1");
        const std::vector<char> eb = e.Bytes();
        r.Check(eb.size() > 2 && (unsigned char)eb[0] == 0xFF && (unsigned char)eb[1] == 0xFE, "missing file: new doc is UTF-16LE with BOM");
    }

    // A file another program holds open without sharing it: nothing may be written over it.
    {
        const std::wstring path = dir + L"\\d-locked.ini";
        WriteText(path, L"[Clock]\r\nTimeSize=77\r\nLog=1\r\n");
        std::vector<char> before, after;
        ReadFileBytes(path, before);
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        r.Check(h != INVALID_HANDLE_VALUE, "locked file: held open by the test");
        IniDoc d;
        r.Check(!d.Load(path) && d.Unread(), "locked file: Load fails and says the file is there");
        d.Set(L"Clock", L"Gap", L"31");
        bool unread = false;
        LoadSettingsFrom(path, &unread);
        r.Check(unread, "locked file: the clock's reader reports it");
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        // Released between the read and the write: the write must still not happen.
        r.Check(!d.Save(path) && ReadFileBytes(path, after) && !before.empty() && after == before, "locked file: Save refuses, the file keeps its settings");
        r.Check(SaveStringTo(path, L"Gap", L"31"), "locked file: a write works once it is released");
        const Settings s = LoadSettingsFrom(path, &unread);
        r.Check(!unread && s.timeSize == 77 && s.gap == 31 && s.log, "locked file: then every setting is there");
        std::vector<char> raw;
        ReadFileBytes(path, after);
        r.Check(d.Load(path, &raw) && !d.Unread() && raw == after, "locked file: then Load works again and hands over its bytes (Undo changes)");
        IniDoc m;
        r.Check(!m.Load(dir + L"\\does-not-exist.ini") && !m.Unread(), "missing file: not taken for a locked one");
    }

    // The backup of a read-only file isn't read-only itself, and one left so by an earlier version is replaced.
    {
        const std::wstring path = dir + L"\\d-backup.ini", bak = path + L".bak";
        auto kept = [&] { std::vector<char> a, b; return ReadFileBytes(path, a) && ReadFileBytes(bak, b) && !a.empty() && a == b; };
        auto write = [&](const wchar_t* text, DWORD attributes) {
            SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
            WriteText(path, text);
            SetFileAttributesW(path.c_str(), attributes); };
        SetFileAttributesW(bak.c_str(), FILE_ATTRIBUTE_NORMAL);   // (left by a run that was stopped)
        DeleteFileW(bak.c_str());
        write(L"[Clock]\r\nGap=1\r\n", FILE_ATTRIBUTE_READONLY);
        r.Check(BackupIni(path) && kept() && !(GetFileAttributesW(bak.c_str()) & FILE_ATTRIBUTE_READONLY), "backup: a read-only file's copy can be written");
        write(L"[Clock]\r\nGap=2\r\n", FILE_ATTRIBUTE_NORMAL);
        r.Check(BackupIni(path) && kept(), "backup: the next one replaces it");
        SetFileAttributesW(bak.c_str(), FILE_ATTRIBUTE_READONLY);
        write(L"[Clock]\r\nGap=3\r\n", FILE_ATTRIBUTE_NORMAL);
        r.Check(BackupIni(path) && kept(), "backup: a read-only copy from before is replaced too");
        DeleteFileW(path.c_str());
        r.Check(!BackupIni(path) && GetLastError() == ERROR_FILE_NOT_FOUND, "backup: nothing to copy without a file");
        SetFileAttributesW(bak.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(bak.c_str());
    }

    // A file another program can be reading for a moment, as a virus scanner does: the write waits for it, but not for ever.
    {
        const std::wstring path = dir + L"\\d-busy.ini";
        WriteText(path, L"[Clock]\r\nTimeSize=77\r\n");
        auto open = [&] { return CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr); };
        HANDLE h = open();
        r.Check(h != INVALID_HANDLE_VALUE, "busy file: held open by the test");
        std::thread scanner([&] { Sleep(120); CloseHandle(h); });
        const bool saved = SaveStringTo(path, L"Gap", L"31");
        scanner.join();
        const Settings s = LoadSettingsFrom(path);
        r.Check(saved && s.timeSize == 77 && s.gap == 31, "busy file: saved as soon as it is free");
        h = open();
        const ULONGLONG t0 = GetTickCount64();
        const bool kept = !SaveStringTo(path, L"Gap", L"32");
        const ULONGLONG took = GetTickCount64() - t0;
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
        r.Check(kept && took < 3000 && LoadSettingsFrom(path).gap == 31 && GetFileAttributesW((path + L".tmp").c_str()) == INVALID_FILE_ATTRIBUTES,
                "busy file: given up after a while, with the file as it was");
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_READONLY);
        r.Check(!SaveStringTo(path, L"Gap", L"32") && LoadSettingsFrom(path).gap == 31, "read-only file: not written over");
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    }

    // (e) a non-ASCII value in each encoding Notepad saves: the clock (LoadSettingsFrom) and the
    // settings window (IniDoc) must both read it, and so must an ASCII key in the same section
    // (a UTF-8 BOM used to hide the whole first section from GetPrivateProfileString).
    {
        static const wchar_t* kCities[] = { L"São Paulo", L"Zürich", L"Kraków" };
        static const char* kEnc[] = { "utf8", "utf8-bom", "utf16le", "ansi" };
        for (int e = 0; e < 4; ++e) {
            for (const wchar_t* city : kCities) {
                const std::string name = std::string(kEnc[e]) + " " + Narrow(city);
                if (e == 3) {   // only where this machine's ANSI code page has the letters
                    BOOL lost = FALSE;
                    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, city, -1, nullptr, 0, nullptr, &lost);
                    if (lost) { r.Note(name + ": SKIP (not in the ANSI code page)"); continue; }
                }
                const std::wstring text = std::wstring(L"[Clock]\r\nWeatherCity=") + city + L"\r\nLog=1\r\n";
                std::vector<char> b;
                if (e == 2) {
                    b = { '\xFF', '\xFE' };
                    const char* p = reinterpret_cast<const char*>(text.data());
                    b.insert(b.end(), p, p + text.size() * sizeof(wchar_t));
                } else {
                    if (e == 1) b = { '\xEF', '\xBB', '\xBF' };
                    const std::vector<char> body = ToBytes(text, e == 3 ? CP_ACP : CP_UTF8);
                    b.insert(b.end(), body.begin(), body.end());
                }
                const std::wstring path = dir + L"\\e-" + std::wstring(kEnc[e], kEnc[e] + strlen(kEnc[e])) + L".ini";
                WriteFileReplace(path, b);
                IniDoc d; d.Load(path);
                std::wstring g;
                const bool got = d.Get(L"Clock", L"WeatherCity", g);
                r.Check(got && g == city, name + ": settings window reads WeatherCity");
                const Settings s = LoadSettingsFrom(path);   // evaluated before the message (argument order is unspecified)
                r.Check(s.weatherCity == city, name + ": clock reads WeatherCity (got \"" + Narrow(s.weatherCity) + "\")");
                r.Check(s.log, name + ": clock reads Log=1 in the same section");

                // The tray menu's write (SaveString): a non-ASCII monitor name into the same section.
                const std::wstring mon = std::wstring(L"Monitor ") + city;
                std::vector<char> after;
                const bool saved = SaveStringTo(path, L"HiddenMonitors", mon) && ReadFileBytes(path, after);
                const Settings s2 = LoadSettingsFrom(path);
                IniDoc d2; d2.LoadBytes(after);
                const std::vector<std::wstring> secs = d2.Sections();
                r.Check(saved && s2.hiddenMonitors == mon && s2.weatherCity == city && s2.log && secs.size() == 1,
                        name + ": tray write keeps one [Clock], the city, and reads back");
                r.Check(after.size() > b.size() && std::equal(b.begin(), b.end(), after.begin()), name + ": tray write only appends the new line (encoding kept)");
            }
        }
    }

    // (f) comments, quotes and encodings that used to go wrong
    RunHandEditedChecks(r, dir);

    // Broken files: whatever is read is written back so that it reads the same, and a change to it is kept.
    {
        std::vector<char> def;
        ReadFileBytes(defPath, def);
        const std::string utf16(def.begin(), def.end());
        const std::string utf8 = "\xEF\xBB\xBF; caf\xC3\xA9\r\n[Clock]\r\nWeatherCity=\"S\xC3\xA3o ;Paulo\" ; home\r\nGap=9\r\n[Monitor 2]\r\nGap=4\r\n";
        size_t unstable = 0, lost = 0;
        for (uint32_t n = 0; n < 4000; ++n) {
            const std::string b = Broken(n % 8 ? utf8 : utf16, n);
            IniDoc d, again;
            d.LoadBytes(std::vector<char>(b.begin(), b.end()));
            const std::vector<char> once = d.Bytes();
            again.LoadBytes(once);
            if (again.Bytes() != once) ++unstable;
            again.Set(L"Clock", L"Gap", L"31");
            IniDoc after;
            after.LoadBytes(again.Bytes());
            std::wstring v;
            if (!after.Get(L"Clock", L"Gap", v) || v != L"31") ++lost;
        }
        r.Check(unstable == 0 && lost == 0, "4,000 broken files: " + std::to_string(unstable) + " change when saved untouched, " + std::to_string(lost) + " lose a change");
    }

    // (g) the key table, the reader and the default ini agree
    RunTableChecks(r, dir, defPath);

    r.log += r.ok ? "\r\nALL PASS\r\n" : "\r\nSOME FAILED\r\n";
    const std::string& s = r.log;
    WriteFileReplace(dir + L"\\ini-test.txt", std::vector<char>(s.begin(), s.end()));
    return r.ok ? 0 : 1;
}
