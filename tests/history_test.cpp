// Tests src/history.h.
#include "../src/history.h"

#include <cstdio>

int failures = 0;

void Check(bool ok, const char* what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    failures += !ok;
}

history::Event Did(const wchar_t* from, const wchar_t* to, bool folder = false,
                   bool merged = false) {
    history::Event event;
    event.item.from = from;
    event.item.to = to;
    event.item.folder = folder;
    event.merged = merged;
    return event;
}

int main() {
    using namespace history;

    auto items = ItemsOf({Did(L"C:\\a\\x.txt", L"D:\\x.txt"),
                          Did(L"C:\\a\\y.txt", L"D:\\y (2).txt")});
    Check(items.size() == 2 && items[1].to == L"D:\\y (2).txt", "two files");

    items = ItemsOf({Did(L"C:\\a\\Trip\\Day 1\\x.jpg", L"D:\\Trip\\Day 1\\x.jpg"),
                     Did(L"C:\\a\\trip\\Day 1", L"D:\\Trip\\Day 1", true),
                     Did(L"C:\\a\\Trip", L"D:\\Trip", true),
                     Did(L"C:\\a\\Trip notes.txt", L"D:\\Trip notes.txt")});
    Check(items.size() == 2 && items[0].from == L"C:\\a\\Trip" &&
              items[1].from == L"C:\\a\\Trip notes.txt",
          "what's in a folder goes with it");

    items = ItemsOf({Did(L"C:\\a\\Trip\\x.jpg", L"D:\\Trip\\x.jpg"),
                     Did(L"C:\\a\\Trip\\New\\y.jpg", L"D:\\Trip\\New\\y.jpg"),
                     Did(L"C:\\a\\Trip\\New", L"D:\\Trip\\New", true),
                     Did(L"C:\\a\\Trip", L"D:\\Trip", true, true)});
    Check(items.size() == 2 && items[0].to == L"D:\\Trip\\x.jpg" &&
              items[1].to == L"D:\\Trip\\New",
          "a folder that was merged stays");

    items = ItemsOf({Did(L"C:\\x", L""), Did(L"C:\\y", L"D:\\y")});
    Check(items.size() == 1, "skipped files don't count");

    Check(MadeCopies(Kind::Extracted) && MadeCopies(Kind::Copied) &&
              MadeCopies(Kind::Compressed) &&
              !MadeCopies(Kind::Moved),
          "undoing an extraction removes what it made");

    std::vector<Entry> entries(2);
    entries[0].id = 7;
    entries[0].time = 134427995766119032ull;
    entries[0].kind = Kind::SortedInbox;
    entries[0].count = 2;
    entries[0].folders = {L"C:\\Pictures\\2026"};
    entries[0].items = {{L"C:\\in\\\x00e9t\x00e9.jpg", L"C:\\out\\b.jpg"},
                        {L"C:\\in\\c", L"C:\\out\\c", true, true, true}};
    entries[1].id = 8;
    entries[1].count = 50000;  // Too many to keep
    std::wstring text = Write(entries);
    auto back = Read(text);
    Check(back.size() == 2 && back[0].id == 7 &&
              back[0].time == entries[0].time &&
              back[0].kind == Kind::SortedInbox &&
              back[0].folders == entries[0].folders &&
              back[0].items.size() == 2 &&
              back[0].items[0].from == entries[0].items[0].from &&
              !back[0].items[0].undone && back[0].items[1].folder &&
              back[0].items[1].replaced && back[0].items[1].undone &&
              back[1].count == 50000 && back[1].items.empty(),
          "reads what it wrote");
    Check(Write(back) == text, "and writes the same again");

    Check(Read(L"").empty() && Read(L"something else\r\nE\t1").empty(),
          "another file");
    Check(Read(text.substr(0, text.find(L"C:\\out\\c"))).empty(),
          "an entry that was cut off isn't used");
    Check(Read(text.substr(0, text.find(L"I\t0"))).size() == 1,
          "an entry without its files");
    Check(Read(L"DualPane history 1\r\nE\t1\t2\t99\t1\r\nI\t0\ta\tb\r\n").empty(),
          "a kind from a newer version");
    Check(Read(L"DualPane history 1\r\nI\t0\ta\tb\r\nF\tx\r\n").empty(),
          "files without an entry");

    std::vector<Entry> old(3);
    uint64_t now = 1000 * kDay;
    old[0].time = now - 31 * kDay;
    old[1].time = now - 29 * kDay;
    old[2].time = now + kDay;  // The clock was changed
    Trim(old, now);
    Check(old.size() == 2 && old[0].time == now - 29 * kDay, "30 days");
    std::vector<Entry> many(600);
    for (size_t i = 0; i < many.size(); i++) {
        many[i].id = i;
        many[i].time = now;
    }
    Trim(many, now);
    Check(many.size() == kMostEntries && many.back().id == 599,
          "keeps the newest");
    std::vector<Entry> large(5);
    for (Entry& entry : large) {
        entry.time = now;
        entry.items.resize(kMostItems);
    }
    Trim(large, now);
    Check(large.size() == 3, "not too many files");
    std::vector<Entry> none;
    Trim(none, now);
    Check(none.empty(), "nothing");

    printf(failures ? "%d FAILED\n" : "all tests passed\n", failures);
    return failures != 0;
}
