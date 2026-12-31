// Names and folders inside archives. Nothing here needs Windows, so it can be
// tested anywhere; reading archives is in archive_engine.cpp and the pane that
// shows them in main.cpp.
//
// An archive can contain any name at all, also ones made to write files
// outside the folder it's extracted to, like "..\..\Startup\a.exe". So every
// name goes through SafePath before it's shown or used.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace archive {

inline std::wstring Lower(std::wstring text) {
    for (wchar_t& c : text) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return text;
}

inline bool EndsWith(const std::wstring& text, const std::wstring& end) {
    return text.size() > end.size() &&
           text.compare(text.size() - end.size(), end.size(), end) == 0;
}

// Names Windows keeps for devices, also with an extension: "NUL", "com1.txt".
inline bool IsDeviceName(const std::wstring& name) {
    std::wstring stem = Lower(name.substr(0, name.find(L'.')));
    while (!stem.empty() && stem.back() == L' ') {
        stem.pop_back();
    }
    if (stem == L"con" || stem == L"prn" || stem == L"aux" || stem == L"nul" ||
        stem == L"conin$" || stem == L"conout$") {
        return true;
    }
    return stem.size() == 4 &&
           (stem.compare(0, 3, L"com") == 0 || stem.compare(0, 3, L"lpt") == 0) &&
           ((stem[3] >= L'0' && stem[3] <= L'9') || stem[3] == 0xB9 ||
            stem[3] == 0xB2 || stem[3] == 0xB3);
}

// One name that Windows takes and that stays in its folder.
inline std::wstring SafeName(std::wstring name) {
    for (wchar_t& c : name) {
        if (c < 32 || std::wstring(L"<>:\"|?*/\\").find(c) != std::wstring::npos ||
            // Characters that turn the text around can hide an extension.
            (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069)) {
            c = L'_';
        }
    }
    constexpr size_t kLongest = 240;
    if (name.size() > kLongest) {
        size_t dot = name.rfind(L'.');
        std::wstring end = dot != std::wstring::npos && name.size() - dot <= 16
                               ? name.substr(dot)
                               : L"";
        name = name.substr(0, kLongest - end.size()) + end;
    }
    // Windows leaves these out at the end, so "a." would be another file, "a".
    for (size_t i = name.size(); i-- > 0 && (name[i] == L'.' || name[i] == L' ');) {
        name[i] = L'_';
    }
    if (IsDeviceName(name)) {
        name = L"_" + name;
    }
    return name;
}

// The path as names separated by "\", never leading out of a folder it's put
// in. Empty if nothing is left of it.
inline std::wstring SafePath(const std::wstring& raw) {
    std::wstring path;
    for (size_t from = 0; from <= raw.size();) {
        size_t end = raw.find_first_of(L"/\\", from);
        if (end == std::wstring::npos) {
            end = raw.size();
        }
        std::wstring name = raw.substr(from, end - from);
        from = end + 1;
        if (name.empty() || name == L"." || name == L"..") {
            continue;
        }
        path += (path.empty() ? L"" : L"\\") + SafeName(name);
    }
    return path;
}

inline std::wstring NameOf(const std::wstring& path) {
    return path.substr(path.find_last_of(L'\\') + 1);
}

inline std::wstring FolderOf(const std::wstring& path) {
    size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? L"" : path.substr(0, slash);
}

// The ends of names that DualPane opens as archives.
inline const std::vector<std::wstring>& ArchiveEndings() {
    static const std::vector<std::wstring> endings = {
        // The longer ones first, for the name without it.
        L".tar.gz", L".tar.bz2", L".tar.xz", L".tar.zst", L".tgz", L".tbz2",
        L".tbz",    L".txz",     L".tzst",   L".zip",     L".7z",  L".rar",
        L".tar",    L".gz",      L".bz2",    L".xz",      L".zst", L".cab"};
    return endings;
}

// "photos.7z.001": the first piece of an archive cut into pieces.
inline bool IsFirstPiece(const std::wstring& name) {
    std::wstring lower = Lower(name);
    return EndsWith(lower, L".7z.001") || EndsWith(lower, L".zip.001") ||
           EndsWith(lower, L".rar.001") || EndsWith(lower, L".tar.001");
}

// "Trip" or "Trip.zip" -> "Trip.7z", for a typed name. Empty if there's no
// name in it.
inline std::wstring NewArchiveName(std::wstring typed, const std::wstring& end) {
    auto trim = [&typed] {
        while (!typed.empty() && (typed.back() == L' ' || typed.back() == L'.')) {
            typed.pop_back();
        }
        typed.erase(0, typed.find_first_not_of(L' ') == std::wstring::npos
                           ? typed.size()
                           : typed.find_first_not_of(L' '));
    };
    trim();
    for (const wchar_t* other : {L".zip", L".7z"}) {
        if (EndsWith(Lower(typed), other)) {
            typed.resize(typed.size() - std::wstring(other).size());
            trim();
            break;
        }
    }
    return typed.empty() ? L"" : SafeName(typed) + end;
}

// Others mean something else in each program.
inline bool FitsZip(const std::wstring& password) {
    for (wchar_t c : password) {
        if (c < 0x20 || c > 0x7E) {
            return false;
        }
    }
    return true;
}

// "Trip.zip", 2 -> "Trip (2).zip"
inline std::wstring NumberedName(const std::wstring& name, int number) {
    size_t dot = name.rfind(L'.');
    if (dot == std::wstring::npos || dot == 0) {
        dot = name.size();
    }
    return name.substr(0, dot) + L" (" + std::to_wstring(number) + L")" +
           name.substr(dot);
}

// Files from several folders can have the same name; in the archive they're
// next to each other.
inline std::vector<std::wstring> DifferentNames(
    const std::vector<std::wstring>& names) {
    std::set<std::wstring> taken;
    for (const std::wstring& name : names) {
        taken.insert(Lower(name));
    }
    std::set<std::wstring> used;
    std::vector<std::wstring> different;
    for (const std::wstring& name : names) {
        std::wstring now = name;
        for (int i = 2; used.count(Lower(now)) ||
                        (now != name && taken.count(Lower(now)));
             i++) {
            now = NumberedName(name, i);
        }
        used.insert(Lower(now));
        different.push_back(now);
    }
    return different;
}

inline bool IsArchiveName(const std::wstring& name) {
    std::wstring lower = Lower(name);
    for (const std::wstring& ending : ArchiveEndings()) {
        if (EndsWith(lower, ending)) {
            return true;
        }
    }
    return IsFirstPiece(name);
}

// Whether there's a TAR inside, which is what one really wants to see.
inline bool IsPackedTar(const std::wstring& name) {
    std::wstring lower = Lower(name);
    for (const wchar_t* ending : {L".tar.gz", L".tar.bz2", L".tar.xz",
                                  L".tar.zst", L".tgz", L".tbz2", L".tbz",
                                  L".txz", L".tzst"}) {
        if (EndsWith(lower, ending)) {
            return true;
        }
    }
    return false;
}

// "photos.part03.rar" -> 3, and where the number is. 0 if it isn't one.
inline unsigned RarPart(const std::wstring& name, size_t& at, size_t& digits) {
    std::wstring lower = Lower(name);
    size_t part = lower.rfind(L".part");
    if (!EndsWith(lower, L".rar") || part == std::wstring::npos || part == 0) {
        return 0;
    }
    at = part + 5;
    digits = lower.size() - 4 - at;
    if (digits == 0 || digits > 5) {
        return 0;
    }
    unsigned number = 0;
    for (size_t i = 0; i < digits; i++) {
        wchar_t c = lower[at + i];
        if (c < L'0' || c > L'9') {
            return 0;
        }
        number = number * 10 + (c - L'0');
    }
    return number;
}

// The piece an archive has to be opened with: "a.part3.rar" -> "a.part1.rar".
inline std::wstring FirstPieceName(const std::wstring& name) {
    size_t at = 0;
    size_t digits = 0;
    if (RarPart(name, at, digits) <= 1) {
        return name;
    }
    std::wstring first = name;
    first.replace(at, digits, std::wstring(digits - 1, L'0') + L"1");
    return first;
}

// What to call the folder for what's inside: "photos.tar.gz" -> "photos".
inline std::wstring ArchiveStem(std::wstring name) {
    if (IsFirstPiece(name)) {
        name.resize(name.size() - 4);
    }
    size_t at = 0;
    size_t digits = 0;
    if (RarPart(name, at, digits)) {
        return SafeName(name.substr(0, at - 5));
    }
    std::wstring lower = Lower(name);
    for (const std::wstring& ending : ArchiveEndings()) {
        if (EndsWith(lower, ending)) {
            name.resize(name.size() - ending.size());
            break;
        }
    }
    return SafeName(name);
}

// Something in an archive.
struct Entry {
    std::wstring path;  // Made safe
    uint32_t index = 0;
    bool folder = false;
    bool link = false;       // A symbolic or hard link: not extracted
    bool encrypted = false;
    bool sizeKnown = false;
    uint64_t size = 0;
    bool crcKnown = false;
    uint32_t crc = 0;        // Of what's in it (CRC-32)
    uint64_t modified = 0;   // As a FILETIME; 0 if it isn't known
    uint32_t attributes = 0;
};

// The folders of an archive. An archive doesn't have to list its folders, only
// the files in them.
class Tree {
   public:
    struct Node {
        std::wstring name;
        std::wstring path;
        bool folder = false;
        int entry = -1;  // In the entries it was made from; -1 if not listed
        int parent = -1;
        uint64_t size = 0;      // Of a folder: everything in it
        uint64_t files = 0;     // In a folder
        uint64_t modified = 0;
        bool encrypted = false;
        std::vector<int> children;
    };

    Tree() { Clear(); }

    explicit Tree(const std::vector<Entry>& entries) {
        Clear();
        for (size_t i = 0; i < entries.size(); i++) {
            const Entry& entry = entries[i];
            if (entry.path.empty()) {
                continue;
            }
            int parent = Folder(FolderOf(entry.path));
            if (entry.folder) {
                Node& node = nodes_[Folder(entry.path)];
                node.entry = static_cast<int>(i);
                node.modified = entry.modified;
                continue;
            }
            // Two files can have the same name in an archive, but not in a
            // folder on disk.
            std::wstring name = NameOf(entry.path);
            std::wstring folder = nodes_[parent].path;
            std::wstring path = Join(folder, name);
            for (int number = 2; known_.count(Lower(path)); number++) {
                path = Join(folder, Numbered(name, number));
            }
            int node = Add(path, parent, false);
            nodes_[node].entry = static_cast<int>(i);
            nodes_[node].size = entry.size;
            nodes_[node].modified = entry.modified;
            nodes_[node].encrypted = entry.encrypted;
            for (int up = parent; up >= 0; up = nodes_[up].parent) {
                nodes_[up].size += entry.size;
                nodes_[up].files++;
                nodes_[up].encrypted |= entry.encrypted;
            }
        }
    }

    const Node& operator[](int node) const { return nodes_[node]; }
    size_t size() const { return nodes_.size(); }

    // The folder or file at a path; 0 is the archive itself, -1 isn't there.
    int Find(const std::wstring& path) const {
        auto found = known_.find(Lower(path));
        return found == known_.end() ? -1 : found->second;
    }

    // This one and everything in it.
    void Collect(int node, std::vector<int>& all) const {
        std::vector<int> open = {node};
        while (!open.empty()) {
            int next = open.back();
            open.pop_back();
            all.push_back(next);
            for (int child : nodes_[next].children) {
                open.push_back(child);
            }
        }
    }

    static std::wstring Join(const std::wstring& folder,
                             const std::wstring& name) {
        return folder.empty() ? name : folder + L"\\" + name;
    }

    static std::wstring Numbered(const std::wstring& name, int number) {
        size_t dot = name.rfind(L'.');
        std::wstring add = L" (" + std::to_wstring(number) + L")";
        if (dot == std::wstring::npos || dot == 0) {
            return name + add;
        }
        return name.substr(0, dot) + add + name.substr(dot);
    }

   private:
    void Clear() {
        nodes_.assign(1, Node());
        nodes_[0].folder = true;
        known_.clear();
        known_[L""] = 0;
    }

    int Add(const std::wstring& path, int parent, bool folder) {
        int node = static_cast<int>(nodes_.size());
        Node made;
        made.name = NameOf(path);
        made.path = path;
        made.folder = folder;
        made.parent = parent;
        nodes_.push_back(std::move(made));
        nodes_[parent].children.push_back(node);
        known_[Lower(path)] = node;
        return node;
    }

    // The folder at this path, made if it isn't there yet, with those above.
    int Folder(const std::wstring& path) {
        int at = 0;
        std::wstring sofar;
        for (size_t from = 0; from < path.size();) {
            size_t end = path.find(L'\\', from);
            if (end == std::wstring::npos) {
                end = path.size();
            }
            std::wstring name = path.substr(from, end - from);
            from = end + 1;
            std::wstring whole = Join(sofar, name);
            // A file can have the name of a folder too.
            for (int number = 2;; number++) {
                auto found = known_.find(Lower(whole));
                if (found == known_.end()) {
                    at = Add(whole, at, true);
                    break;
                }
                if (nodes_[found->second].folder) {
                    at = found->second;
                    break;
                }
                whole = Join(sofar, Numbered(name, number));
            }
            sofar = nodes_[at].path;
        }
        return at;
    }

    std::vector<Node> nodes_;
    std::map<std::wstring, int> known_;  // By path in small letters
};

}  // namespace archive
