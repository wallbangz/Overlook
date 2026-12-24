#pragma once
#include <string>
#include <vector>

// Line-based editor for Overlook.ini: changes only the lines it is asked to.
class IniDoc {
public:
    // false if missing/unreadable: then an empty doc (UTF-16LE + BOM, CRLF). raw: the file's bytes as read.
    bool Load(const std::wstring& path, std::vector<char>* raw = nullptr);
    bool Unread() const { return unread_; }   // the last Load found a file it couldn't read (locked by another program)
    bool LoadBytes(const std::vector<char>& bytes);
    std::vector<char> Bytes() const;       // encoded back in the file's own encoding (an ANSI file
                                           // that now holds characters its code page can't: UTF-8 + BOM)
    bool Save(const std::wstring& path) const;   // WriteFileReplace(path, Bytes()); false after an Unread Load,
                                                 // whose empty doc would wipe the settings in the file
    // Value as the app reads it: first matching key in the first matching section (names compared
    // case-insensitively, trimmed), inline " ;comment" and quotes around it stripped, whitespace trimmed.
    // false if absent.
    bool Get(const std::wstring& section, const std::wstring& key, std::wstring& value) const;
    bool Has(const std::wstring& section, const std::wstring& key) const;
    // Get then gives `value` back: it is written in quotes if it has to be. The line keeps its comment.
    void Set(const std::wstring& section, const std::wstring& key, const std::wstring& value);
    bool Remove(const std::wstring& section, const std::wstring& key);   // deletes that one line
    std::vector<std::wstring> Sections() const;   // section names in file order, as written (trimmed); repeats listed once
    bool HasSection(const std::wstring& section) const;

private:
    struct Line { std::wstring text, eol; };   // eol is L"\r\n", L"\n" or empty (last line only)
    enum class Enc { Utf16, Utf8, Ansi };
    struct Loc { size_t key, header, last; };   // npos when absent; last = last key line of the section (or header)
    Loc Locate(const std::wstring& section, const std::wstring& key) const;
    std::wstring NewEol() const;

    std::vector<Line> lines_;
    Enc enc_ = Enc::Utf16;
    bool bom_ = true;
    bool bigEndian_ = false;   // UTF-16BE
    bool crlf_ = true;   // dominant line ending, used for new lines
    bool unread_ = false;

    friend struct IniTestAccess;   // the self test inspects the lines
};

bool ReadFileBytes(const std::wstring& path, std::vector<char>& out);   // false: GetLastError says why
// Writes to "<path>.tmp" in the same folder, then ReplaceFileW (keeps ACLs/attributes); if the
// target doesn't exist, MoveFileExW. If ReplaceFileW fails after removing or keeping the original
// but before moving the new file in, MoveFileExW finishes the job. Leaves no temp file behind on failure, unless
// the original is gone and the temp file is all there is.
// While another program holds the file open, it tries again for up to half a second.
bool WriteFileReplace(const std::wstring& path, const std::vector<char>& bytes);
// The first call in this process copies path to path + ".bak" (overwriting); later calls do nothing. A copy
// that failed on an existing file (locked) is tried again at the next call.
bool BackupIniOnce(const std::wstring& path);
// --ini-test <folder>: round-trip checks, report in <folder>\ini-test.txt; returns 0 when all pass.
int RunIniTest(const std::wstring& dir);
