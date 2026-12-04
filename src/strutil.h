#pragma once
// Small string helpers shared by several files.
#include <windows.h>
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
