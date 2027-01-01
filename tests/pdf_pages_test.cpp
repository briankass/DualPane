// Checks the order of pages in the PDF pages window, and names of new PDFs.
#include "../src/pdf_pages.h"

#include <cstdio>

using namespace pdfpages;

static int failures = 0;

static void Check(bool ok, const char* what) {
    if (!ok) {
        failures++;
        printf("FAILED: %s\n", what);
    }
}

static Layout Make(std::vector<int> counts) {
    Layout layout;
    for (size_t i = 0; i < counts.size(); i++) {
        Group group;
        group.source = static_cast<int>(i);
        for (int page = 0; page < counts[i]; page++) {
            group.pages.push_back({static_cast<int>(i), page});
        }
        layout.groups.push_back(group);
    }
    return layout;
}

// "a0 a1|b0"
static std::string Text(const Layout& layout) {
    std::string text;
    for (const Group& group : layout.groups) {
        text += text.empty() ? "" : "|";
        for (size_t i = 0; i < group.pages.size(); i++) {
            text += (i ? " " : "") + std::string(1, char('a' + group.pages[i].source)) +
                    std::to_string(group.pages[i].page);
        }
    }
    return text;
}

static void Pick(Layout& layout, std::vector<size_t> numbers) {
    PickAll(layout, false);
    for (size_t number : numbers) {
        At(layout, number)->picked = true;
    }
}

int main() {
    Layout layout = Make({4, 2});
    Check(Count(layout) == 6, "count");
    Check(At(layout, 4)->source == 1 && !At(layout, 6), "at");
    Pick(layout, {0});
    Check(MovePicked(layout, 0, 3) && Text(layout) == "a1 a2 a0 a3|b0 b1", "later");
    Check(!MovePicked(layout, 0, 2) && !MovePicked(layout, 0, 3), "same place");
    Check(MovePicked(layout, 0, 0) && Text(layout) == "a0 a1 a2 a3|b0 b1", "earlier");
    Pick(layout, {1, 3});
    Check(MovePicked(layout, 0, 2) && Text(layout) == "a0 a1 a3 a2|b0 b1",
          "apart, between them");
    Pick(layout, {0, 5});
    Check(MovePicked(layout, 1, 1) && Text(layout) == "a1 a3 a2|b0 a0 b1",
          "from two groups");
    Check(CountPicked(layout) == 2, "still picked");
    layout = Make({1, 2, 1});
    Pick(layout, {0});
    Check(MovePicked(layout, 1, 99) && Text(layout) == "b0 b1 a0|c0", "empty group");
    Check(MoveGroup(layout, 0, 2) && Text(layout) == "c0|b0 b1 a0", "group to end");
    Check(MoveGroup(layout, 1, 0) && Text(layout) == "b0 b1 a0|c0", "group to start");
    Check(!MoveGroup(layout, 0, 1) && !MoveGroup(layout, 5, 0), "group stays");
    PickAll(layout, false);
    PickRange(layout, 2, 1);
    Check(CountPicked(layout) == 2, "range");
    TurnPicked(layout, -90);
    Check(At(layout, 1)->turn == 270 && At(layout, 0)->turn == 0, "left");
    TurnPicked(layout, 90);
    TurnPicked(layout, 90);
    Check(At(layout, 2)->turn == 90, "right");
    RemovePicked(layout);
    Check(Text(layout) == "b0|c0", "removed");

    auto name = [](std::vector<int> pages, int source = 0) {
        std::vector<Page> list;
        for (int page : pages) {
            list.push_back({source, page});
        }
        return NameForPages(L"trip.v2.pdf", list, 0);
    };
    Check(name({2, 3, 4}) == L"trip.v2 pages 3-5.pdf", "pages 3-5");
    Check(name({2, 3, 7}) == L"trip.v2 pages 3-4, 8.pdf", "pages 3-4, 8");
    Check(name({6}) == L"trip.v2 page 7.pdf", "page 7");
    Check(name({6, 2}) == L"trip.v2 2 pages.pdf", "backwards");
    Check(name({6}, 1) == L"trip.v2 1 page.pdf", "of another file");
    Check(name({0, 2, 4, 6, 8, 10, 12, 14, 16, 18}) == L"trip.v2 10 pages.pdf",
          "too long");
    Check(WithPdf(L"a") == L"a.pdf" && WithPdf(L"a.PDF") == L"a.PDF" &&
              WithPdf(L".pdf") == L".pdf.pdf",
          "ending");
    printf(failures ? "%d failed\n" : "all tests passed\n", failures);
    return failures != 0;
}
