#pragma once
// Small string helpers shared by several files.
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <string>

// UTF-8 <-> UTF-16. Invalid input gives an empty string.
inline std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

inline std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

// For the self-tests: `s` with a few bytes changed, dropped, doubled or cut off, the same way at every run.
// What reads files and replies must take any of it.
inline std::string Broken(std::string s, uint32_t seed) {
    uint32_t x = seed * 2654435761u + 1;
    auto roll = [&x](size_t n) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return n ? x % n : 0; };
    static const char kOdd[] = "\"\\[]{}:,;=-+.eE019u \r\n\t\0\xFF\xFE\xD8\x80";
    for (size_t k = 1 + roll(6); k > 0 && !s.empty(); --k) {
        const size_t at = roll(s.size()), n = std::min(s.size() - at, 1 + roll(40));
        switch (roll(6)) {
        case 0: s[at] = (char)roll(256); break;
        case 1: s[at] = kOdd[roll(sizeof(kOdd) - 1)]; break;
        case 2: s.insert(at, 1, kOdd[roll(sizeof(kOdd) - 1)]); break;
        case 3: s.erase(at, n); break;
        case 4: s.insert(at, s.substr(at, n)); break;
        default: if (roll(8) == 0) s.resize(at); else s.insert(at, std::to_string(roll(1000000)) + "e" + std::to_string(roll(400)));
        }
    }
    return s;
}

// `s` without leading and trailing white space.
inline std::wstring Trim(const std::wstring& s) {
    size_t b = 0, e = s.size();
    while (b < e && iswspace(s[b])) ++b;
    while (e > b && iswspace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

// A command-line value: `s` without leading and trailing white space and quotes.
inline std::wstring TrimArg(const std::wstring& s) {
    size_t b = 0, e = s.size();
    while (b < e && (iswspace(s[b]) || s[b] == L'"')) ++b;
    while (e > b && (iswspace(s[e - 1]) || s[e - 1] == L'"')) --e;
    return s.substr(b, e - b);
}
