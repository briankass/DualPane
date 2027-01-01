// What DualPane did to files, so it can be undone later, and how that is
// saved. Nothing here needs Windows, so it can be tested anywhere; doing and
// undoing it is in main.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <set>
#include <string>
#include <vector>

namespace history {

enum class Kind {
    Moved,
    Copied,
    Renamed,
    Deleted,
    Synced,
    SortedPhotos,
    SortedInbox,
    Extracted,
    Compressed,
    SortedFolder,
    MadePdf,
    Count
};

struct Item {
    std::wstring from;
    std::wstring to;  // For deleted ones, the file in the Recycle Bin
    bool folder = false;
    bool replaced = false;  // Another file that had its new name
    bool undone = false;
};

struct Entry {
    uint64_t id = 0;
    uint64_t time = 0;  // As a FILETIME, when it was finished
    Kind kind = Kind::Moved;
    size_t count = 0;  // More than there are items if there were too many
    std::vector<std::wstring> folders;  // Made for the files
    std::vector<Item> items;
};

// One thing Windows says it did, in the order it did them.
struct Event {
    Item item;
    bool merged = false;  // A folder that went into one that was there
};

constexpr size_t kMostItems = 20000;  // In one entry
constexpr size_t kMostEntries = 500;
constexpr uint64_t kDay = 24ull * 60 * 60 * 10000000;
constexpr uint64_t kKeepFor = 30 * kDay;

// Whether undoing it removes what was made, rather than moving things back.
inline bool MadeCopies(Kind kind) {
    return kind == Kind::Copied || kind == Kind::Synced ||
           kind == Kind::Extracted || kind == Kind::Compressed ||
           kind == Kind::MadePdf;
}

inline std::wstring Lower(std::wstring text) {
    for (wchar_t& c : text) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return text;
}

// Windows also names what is inside a folder it copied or moved. Those go
// with their folder, unless that was merged into another: then the folder
// itself must stay, with what was in it before, and only the files count.
inline std::vector<Item> ItemsOf(const std::vector<Event>& events) {
    std::set<std::wstring> whole;
    for (const Event& event : events) {
        if (event.item.folder && !event.merged) {
            whole.insert(Lower(event.item.from));
        }
    }
    std::vector<Item> items;
    for (const Event& event : events) {
        if (event.merged || event.item.from.empty() || event.item.to.empty()) {
            continue;
        }
        std::wstring above = Lower(event.item.from);
        bool inside = false;
        for (size_t slash; !inside && (slash = above.find_last_of(L'\\')) !=
                                          std::wstring::npos;) {
            above.resize(slash);
            inside = whole.count(above) != 0;
        }
        if (!inside) {
            items.push_back(event.item);
        }
    }
    return items;
}

// Leaves out what is too old, and the oldest if there are too many. The
// newest entry is the last.
inline void Trim(std::vector<Entry>& entries, uint64_t now) {
    std::erase_if(entries, [now](const Entry& entry) {
        return entry.time < now && now - entry.time > kKeepFor;
    });
    size_t items = 0;
    size_t keep = 0;
    while (keep < entries.size() && keep < kMostEntries) {
        items += entries[entries.size() - 1 - keep].items.size();
        if (keep > 0 && items > 3 * kMostItems) {
            break;
        }
        keep++;
    }
    entries.erase(entries.begin(), entries.end() - keep);
}

constexpr wchar_t kFirstLine[] = L"DualPane history 1";

// Paths can't have tabs or line breaks in them.
inline std::wstring Write(const std::vector<Entry>& entries) {
    std::wstring text = kFirstLine;
    text += L"\r\n";
    for (const Entry& entry : entries) {
        text += L"E\t" + std::to_wstring(entry.id) + L"\t" +
                std::to_wstring(entry.time) + L"\t" +
                std::to_wstring(static_cast<int>(entry.kind)) + L"\t" +
                std::to_wstring(entry.count) + L"\r\n";
        for (const std::wstring& folder : entry.folders) {
            text += L"F\t" + folder + L"\r\n";
        }
        for (const Item& item : entry.items) {
            int flags = item.folder | item.replaced << 1 | item.undone << 2;
            text += L"I\t" + std::to_wstring(flags) + L"\t" + item.from +
                    L"\t" + item.to + L"\r\n";
        }
    }
    return text;
}

inline bool ReadNumber(const std::wstring& text, uint64_t& number) {
    if (text.empty() || text.size() > 19) {
        return false;
    }
    number = 0;
    for (wchar_t c : text) {
        if (c < L'0' || c > L'9') {
            return false;
        }
        number = number * 10 + (c - L'0');
    }
    return true;
}

// Lines it doesn't know are left out, and an entry with a broken line in it
// too: undoing half of something would be a surprise.
inline std::vector<Entry> Read(const std::wstring& text) {
    std::vector<Entry> entries;
    std::set<uint64_t> broken;
    bool first = true;
    bool open = false;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find(L'\n', at);
        if (end == std::wstring::npos) {
            end = text.size();
        }
        std::wstring line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == L'\r') {
            line.pop_back();
        }
        if (first) {
            if (line != kFirstLine) {
                return {};
            }
            first = false;
            continue;
        }
        std::vector<std::wstring> parts;
        for (size_t from = 0;;) {
            size_t tab = line.find(L'\t', from);
            parts.push_back(line.substr(from, tab - from));
            if (tab == std::wstring::npos) {
                break;
            }
            from = tab + 1;
        }
        if (parts[0] == L"E") {
            Entry entry;
            uint64_t kind = 0;
            uint64_t count = 0;
            open = parts.size() == 5 && ReadNumber(parts[1], entry.id) &&
                   ReadNumber(parts[2], entry.time) &&
                   ReadNumber(parts[3], kind) && ReadNumber(parts[4], count) &&
                   kind < static_cast<uint64_t>(Kind::Count);
            if (open) {
                entry.kind = static_cast<Kind>(kind);
                entry.count = static_cast<size_t>(count);
                entries.push_back(std::move(entry));
            }
        } else if (open && parts[0] == L"F" && parts.size() == 2) {
            entries.back().folders.push_back(parts[1]);
        } else if (open && parts[0] == L"I") {
            uint64_t flags = 0;
            if (parts.size() == 4 && ReadNumber(parts[1], flags) &&
                !parts[2].empty() && !parts[3].empty()) {
                entries.back().items.push_back({parts[2], parts[3],
                                                (flags & 1) != 0,
                                                (flags & 2) != 0,
                                                (flags & 4) != 0});
            } else {
                broken.insert(entries.back().id);
            }
        }
    }
    std::erase_if(entries, [&](const Entry& entry) {
        return broken.count(entry.id) ||
               (entry.items.size() != entry.count && !entry.items.empty());
    });
    return entries;
}

}  // namespace history
