// What can go when a folder is cleaned up, and where the rest belongs. Nothing
// here needs Windows, so it can be tested anywhere; looking at the folder and
// moving things is in main.cpp.
//
// When in doubt, something isn't junk.
#pragma once

#include <cstdint>
#include <cwctype>
#include <functional>
#include <string>
#include <vector>

#include "archive_paths.h"
#include "inbox_sort.h"

namespace cleanup {

constexpr uint64_t kDay = 24ull * 60 * 60 * 10000000;  // As in a FILETIME
constexpr uint64_t kOldInstaller = 30 * kDay;
constexpr uint64_t kStoppedDownload = 7 * kDay;
constexpr uint64_t kEmptyFolder = kDay;  // One may just have been made
constexpr uint64_t kOldFile = 180 * kDay;
constexpr uint64_t kLargeFile = 100ull * 1024 * 1024;

// Lowercase, with its dot. Empty if there's none.
inline std::wstring ExtensionOf(const std::wstring& name) {
    size_t dot = name.rfind(L'.');
    return dot == std::wstring::npos ? L"" : archive::Lower(name.substr(dot));
}

// How long something has been in the folder. Copying a file gives it a new
// creation time, and unpacking one can give it an old one, so the newer of the
// two counts. A time in the future counts as now.
inline uint64_t AgeOf(uint64_t created, uint64_t modified, uint64_t now) {
    uint64_t arrived = created > modified ? created : modified;
    return arrived < now ? now - arrived : 0;
}

// Whether it's a picture of the screen, by the name Windows and phones give
// them: "Screenshot 2026-12-31 093752.png", "Screenshot (12).png",
// "Screenshot_20261231-093752_Maps.jpg".
inline bool IsScreenshot(const std::wstring& name) {
    std::wstring lower = archive::Lower(name);
    if (lower.compare(0, 10, L"screenshot") != 0 &&
        lower.compare(0, 11, L"screen shot") != 0) {
        return false;
    }
    std::wstring extension = ExtensionOf(name);
    for (const wchar_t* one :
         {L".png", L".jpg", L".jpeg", L".webp", L".heic", L".bmp", L".jxr"}) {
        if (extension == one) {
            return true;
        }
    }
    return false;
}

// What browsers call a file they haven't finished.
inline bool IsUnfinishedDownload(const std::wstring& name) {
    std::wstring extension = ExtensionOf(name);
    for (const wchar_t* one : {L".crdownload", L".part", L".partial",
                               L".opdownload", L".download"}) {
        if (extension == one) {
            return true;
        }
    }
    return false;
}

// Whether a text calls something a setup program.
inline bool SaysSetup(const std::wstring& text) {
    std::wstring lower = archive::Lower(text);
    if (lower.find(L"uninstall") != std::wstring::npos ||
        lower.find(L"portable") != std::wstring::npos) {
        return false;
    }
    size_t install = lower.find(L"install");  // But not "InstalledFonts"
    return lower.find(L"setup") != std::wstring::npos ||
           (install != std::wstring::npos &&
            lower.compare(install, 9, L"installed") != 0);
}

// Windows' own kinds of packages are always installers. An .exe only is if its
// name says so, or what it says about itself (`about`): it could be a program
// that runs as it is.
inline bool IsInstaller(const std::wstring& name, const std::wstring& about) {
    std::wstring extension = ExtensionOf(name);
    for (const wchar_t* one : {L".msi", L".msix", L".msixbundle", L".appx",
                               L".appxbundle"}) {
        if (extension == one) {
            return true;
        }
    }
    if (extension != L".exe" ||
        archive::Lower(name).find(L"portable") != std::wstring::npos) {
        return false;
    }
    return SaysSetup(name.substr(0, name.size() - 4)) || SaysSetup(about);
}

// Whether the name looks like one that was given to a copy: "beach (1).jpg",
// "beach - Copy.jpg".
inline bool IsCopyName(const std::wstring& name) {
    size_t dot = name.rfind(L'.');
    std::wstring stem =
        archive::Lower(dot == std::wstring::npos ? name : name.substr(0, dot));
    if (stem.find(L" - copy") != std::wstring::npos) {
        return true;
    }
    size_t open = stem.rfind(L'(');
    if (stem.empty() || stem.back() != L')' || open == std::wstring::npos ||
        open == 0 || open + 2 > stem.size() - 1) {
        return false;
    }
    for (size_t i = open + 1; i + 1 < stem.size(); i++) {
        if (stem[i] < L'0' || stem[i] > L'9') {
            return false;
        }
    }
    return true;
}

struct Same {
    std::wstring name;
    uint64_t created = 0;
};

// Which of the files that are the same stays.
inline size_t KeepOf(const std::vector<Same>& files) {
    size_t best = 0;
    for (size_t i = 1; i < files.size(); i++) {
        const Same& a = files[i];
        const Same& b = files[best];
        bool copyA = IsCopyName(a.name);
        bool copyB = IsCopyName(b.name);
        if (copyA != copyB) {
            best = copyA ? best : i;
        } else if (a.name.size() != b.name.size()) {
            best = a.name.size() < b.name.size() ? i : best;
        } else if (a.created < b.created) {
            best = i;
        }
    }
    return best;
}

// Archives that hold a folder's worth of files and are in one piece.
inline bool CanBeUnpacked(const std::wstring& name) {
    size_t at = 0;
    size_t digits = 0;
    std::wstring extension = ExtensionOf(name);
    return (extension == L".zip" || extension == L".7z" || extension == L".rar" ||
            extension == L".tar") &&
           archive::RarPart(name, at, digits) == 0;
}

// The one folder that everything in the archive is in. Empty if there's none.
inline std::wstring OnlyFolder(const std::vector<archive::Entry>& entries) {
    std::wstring only;
    for (const archive::Entry& entry : entries) {
        size_t slash = entry.path.find(L'\\');
        if (slash == std::wstring::npos && !entry.folder) {
            return L"";
        }
        std::wstring first = entry.path.substr(0, slash);
        if (only.empty()) {
            only = first;
        } else if (archive::Lower(first) != archive::Lower(only)) {
            return L"";
        }
    }
    return only;
}

// Whether every file in the archive is on the disk too. `same` tells whether
// one is, and holds the same.
inline bool IsUnpacked(const std::vector<archive::Entry>& entries,
                       const std::function<bool(const archive::Entry&)>& same) {
    size_t files = 0;
    for (const archive::Entry& entry : entries) {
        if (entry.link) {
            return false;  // Can't tell
        }
        if (entry.folder) {
            continue;
        }
        if (entry.path.empty() || !entry.sizeKnown ||
            (entry.size && !entry.crcKnown) || !same(entry)) {
            return false;
        }
        files++;
    }
    return files > 0;
}

// Files that programs and projects need as they are, also when two are the
// same. In a folder with these, nothing is chosen beforehand.
inline bool IsProgramPart(const std::wstring& name) {
    std::wstring lower = archive::Lower(name);
    std::wstring extension = ExtensionOf(name);
    for (const wchar_t* one : {L".dll", L".sys", L".sln", L".vcxproj", L".csproj"}) {
        if (extension == one) {
            return true;
        }
    }
    return lower == L".git" || lower == L"package.json" ||
           lower == L"node_modules" || lower == L"makefile" ||
           lower == L"unins000.exe" || lower == L"uninstall.exe";
}

enum class Place { Pictures, Videos, Music, Documents, Archives, Other, Count };

inline Place PlaceOf(const std::wstring& name) {
    switch (inboxsort::GroupOf(ExtensionOf(name))) {
        case inboxsort::Group::Photos: return Place::Pictures;
        case inboxsort::Group::Videos: return Place::Videos;
        case inboxsort::Group::Music: return Place::Music;
        case inboxsort::Group::Documents: return Place::Documents;
        default: break;
    }
    return archive::IsArchiveName(name) ? Place::Archives : Place::Other;
}

}  // namespace cleanup
