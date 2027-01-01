// The pages in the PDF pages window: their order, which are picked, and the
// names new PDFs get. Nothing here needs Windows, so it can be tested anywhere.
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace pdfpages {

struct Page {
    int source = 0;
    int page = 0;  // In its file, from 0
    int turn = 0;  // Clockwise
    bool picked = false;
};

// The pages that are shown together. They start as those of one file.
struct Group {
    int source = 0;
    bool open = true;
    std::vector<Page> pages;
};

struct Layout {
    std::vector<Group> groups;
};

inline size_t Count(const Layout& layout) {
    size_t count = 0;
    for (const Group& group : layout.groups) {
        count += group.pages.size();
    }
    return count;
}

inline std::vector<Page> Pages(const Layout& layout, bool onlyPicked = false) {
    std::vector<Page> pages;
    for (const Group& group : layout.groups) {
        for (const Page& page : group.pages) {
            if (page.picked || !onlyPicked) {
                pages.push_back(page);
            }
        }
    }
    return pages;
}

inline size_t CountPicked(const Layout& layout) {
    return Pages(layout, true).size();
}

// The page with this number, counted over all groups from 0.
inline Page* At(Layout& layout, size_t number) {
    for (Group& group : layout.groups) {
        if (number < group.pages.size()) {
            return &group.pages[number];
        }
        number -= group.pages.size();
    }
    return nullptr;
}

inline void PickAll(Layout& layout, bool picked) {
    for (Group& group : layout.groups) {
        for (Page& page : group.pages) {
            page.picked = picked;
        }
    }
}

// Picks from one page to another, whichever comes first.
inline void PickRange(Layout& layout, size_t from, size_t to) {
    for (size_t i = std::min(from, to); i <= std::max(from, to); i++) {
        if (Page* page = At(layout, i)) {
            page->picked = true;
        }
    }
}

inline void DropEmpty(Layout& layout) {
    std::erase_if(layout.groups,
                  [](const Group& group) { return group.pages.empty(); });
}

inline void TurnPicked(Layout& layout, int degrees) {
    for (Group& group : layout.groups) {
        for (Page& page : group.pages) {
            if (page.picked) {
                page.turn = ((page.turn + degrees) % 360 + 360) % 360;
            }
        }
    }
}

inline void RemovePicked(Layout& layout) {
    for (Group& group : layout.groups) {
        std::erase_if(group.pages, [](const Page& page) { return page.picked; });
    }
    DropEmpty(layout);
}

// Puts the picked pages in front of the page `index` of a group, or at its end.
// False if that changes nothing.
inline bool MovePicked(Layout& layout, size_t group, size_t index) {
    if (group >= layout.groups.size()) {
        return false;
    }
    std::vector<Page> moved = Pages(layout, true);
    if (moved.empty()) {
        return false;
    }
    auto order = [&layout] {
        std::vector<std::pair<size_t, std::pair<int, int>>> all;
        for (size_t i = 0; i < layout.groups.size(); i++) {
            for (const Page& page : layout.groups[i].pages) {
                all.push_back({i, {page.source, page.page}});
            }
        }
        return all;
    };
    auto before = order();
    std::vector<Page>& target = layout.groups[group].pages;
    index = std::min(index, target.size());
    index -= static_cast<size_t>(
        std::count_if(target.begin(), target.begin() + static_cast<ptrdiff_t>(index),
                      [](const Page& page) { return page.picked; }));
    for (Group& one : layout.groups) {
        std::erase_if(one.pages, [](const Page& page) { return page.picked; });
    }
    target.insert(target.begin() + static_cast<ptrdiff_t>(index), moved.begin(),
                  moved.end());
    bool changed = order() != before;
    DropEmpty(layout);
    return changed;
}

// Puts a group in front of another, or at the end.
inline bool MoveGroup(Layout& layout, size_t from, size_t to) {
    if (from >= layout.groups.size() || to > layout.groups.size() || to == from ||
        to == from + 1) {
        return false;
    }
    Group group = std::move(layout.groups[from]);
    layout.groups.erase(layout.groups.begin() + static_cast<ptrdiff_t>(from));
    layout.groups.insert(
        layout.groups.begin() + static_cast<ptrdiff_t>(to > from ? to - 1 : to),
        std::move(group));
    return true;
}

// "report" for "report.pdf".
inline std::wstring BaseName(const std::wstring& name) {
    size_t dot = name.rfind(L'.');
    return dot == std::wstring::npos || dot == 0 ? name : name.substr(0, dot);
}

// "3-5, 8" for pages counted from 0 that go up; empty if they don't.
inline std::wstring RangeText(const std::vector<Page>& pages) {
    std::wstring text;
    for (size_t i = 0; i < pages.size();) {
        size_t last = i;
        while (last + 1 < pages.size() &&
               pages[last + 1].page == pages[last].page + 1) {
            last++;
        }
        if (last + 1 < pages.size() && pages[last + 1].page <= pages[last].page) {
            return L"";
        }
        text += (text.empty() ? L"" : L", ") + std::to_wstring(pages[i].page + 1);
        if (last > i) {
            text += L"-" + std::to_wstring(pages[last].page + 1);
        }
        i = last + 1;
    }
    return text;
}

// "trip pages 3-5.pdf" for pages taken out of "trip.pdf".
inline std::wstring NameForPages(const std::wstring& file,
                                 const std::vector<Page>& pages, int main) {
    bool same = std::all_of(pages.begin(), pages.end(),
                            [main](const Page& page) { return page.source == main; });
    std::wstring range = same ? RangeText(pages) : L"";
    std::wstring what =
        range.empty() || range.size() > 24
            ? std::to_wstring(pages.size()) + (pages.size() == 1 ? L" page" : L" pages")
            : (pages.size() == 1 ? L"page " : L"pages ") + range;
    return BaseName(file) + L" " + what + L".pdf";
}

// Adds ".pdf" to what someone typed, unless it's there.
inline std::wstring WithPdf(const std::wstring& name) {
    if (name.size() > 4) {
        std::wstring end = name.substr(name.size() - 4);
        for (wchar_t& c : end) {
            c = c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c;
        }
        if (end == L".pdf") {
            return name;
        }
    }
    return name + L".pdf";
}

}  // namespace pdfpages
