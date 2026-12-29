// Opens and extracts archives of all kinds, on Windows. The first argument is
// the folder made by make_archives.py, the second the one with the RAR files.
#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>

#include "../src/archive_engine.h"

namespace fs = std::filesystem;
using namespace archive;

int failures = 0;

void Check(bool ok, const std::wstring& what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", fs::path(what).string().c_str());
    std::fflush(stdout);
    failures += !ok;
}

std::string Read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

fs::path out;
std::wstring scratch;
int number = 0;

struct Opened {
    Status status = Status::Failed;
    std::unique_ptr<Reader> reader;
};

Opened OpenOne(const fs::path& path, const std::wstring& password = L"") {
    Opened opened;
    opened.status = Open(path.wstring(), password, scratch, nullptr,
                         opened.reader);
    return opened;
}

// Extracts everything like DualPane does it.
Extracted All(Reader& reader, const std::wstring& password, fs::path& to,
              const std::string& zone = "", const Progress& progress = nullptr) {
    to = out / (L"to" + std::to_wstring(++number));
    fs::create_directories(to);
    Tree tree(reader.Entries());
    std::vector<Want> wanted;
    for (size_t i = 1; i < tree.size(); i++) {
        int entry = tree[static_cast<int>(i)].entry;
        if (entry >= 0 && !reader.Entries()[entry].link) {
            wanted.push_back({reader.Entries()[entry].index,
                              to.wstring() + L"\\" + tree[static_cast<int>(i)].path});
        }
    }
    return reader.Extract(wanted, password, zone, progress);
}

std::map<std::wstring, std::string> Contents(const fs::path& folder) {
    std::map<std::wstring, std::string> all;
    for (const auto& item : fs::recursive_directory_iterator(folder)) {
        all[fs::relative(item.path(), folder).wstring()] =
            item.is_directory() ? "folder" : Read(item.path());
    }
    return all;
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        return 2;
    }
    fs::path made = fs::absolute(argv[1]);
    fs::path rars = fs::absolute(argv[2]);
    out = made / "out";
    fs::remove_all(out);
    fs::create_directories(out / "scratch");
    scratch = (out / "scratch").wstring();
    auto expected = Contents(made / "files");

    for (const wchar_t* name :
         {L"plain.zip", L"plain.7z", L"solid.7z", L"plain.tar", L"plain.tar.gz",
          L"plain.tar.bz2", L"plain.tar.xz", L"pieces.7z.001"}) {
        Opened opened = OpenOne(made / name);
        fs::path to;
        bool ok = opened.status == Status::Ok;
        if (ok) {
            Extracted result = All(*opened.reader, L"", to);
            ok = result.status == Status::Ok && result.problems.empty() &&
                 result.files == 4 && Contents(to) == expected;
            ok = ok && fs::last_write_time(to / "readme.txt")
                               .time_since_epoch().count() / 20000000 ==
                           fs::last_write_time(made / "files" / "readme.txt")
                               .time_since_epoch().count() / 20000000;
        }
        Check(ok, name);
    }
    Check(fs::is_empty(scratch), L"nothing left of the TARs inside");
    {
        Opened opened = OpenOne(made / "readme.txt.gz");
        fs::path to;
        Check(opened.status == Status::Ok && opened.reader->Entries().size() == 1 &&
                  All(*opened.reader, L"", to).files == 1 &&
                  Read(to / "readme.txt") == expected[L"readme.txt"],
              L"one file in a .gz");
    }
    for (const wchar_t* name : {L"locked.zip", L"aes.zip", L"locked.7z"}) {
        Opened opened = OpenOne(made / name);
        fs::path to;
        Status none = All(*opened.reader, L"", to).status;
        Status wrong = All(*opened.reader, L"wrong", to).status;
        Status right = All(*opened.reader, L"secret", to).status;
        Check(none == Status::NeedPassword && wrong == Status::WrongPassword &&
                  right == Status::Ok && Contents(to) == expected,
              std::wstring(name) + L", with a password: " +
                  std::to_wstring(static_cast<int>(none)) + L" " +
                  std::to_wstring(static_cast<int>(wrong)) + L" " +
                  std::to_wstring(static_cast<int>(right)));
    }
    {
        Opened opened = OpenOne(made / "hidden.7z", L"secret");
        fs::path to;
        Check(OpenOne(made / "hidden.7z").status == Status::NeedPassword &&
                  OpenOne(made / "hidden.7z", L"wrong").status ==
                      Status::WrongPassword &&
                  opened.status == Status::Ok &&
                  All(*opened.reader, L"secret", to).status == Status::Ok &&
                  Contents(to) == expected,
              L"names hidden behind the password too");
    }
    for (const wchar_t* name : {L"rar3-subdirs.rar", L"rar5-subdirs.rar"}) {
        Opened opened = OpenOne(rars / name);
        fs::path to;
        Extracted result;
        bool ok = opened.status == Status::Ok;
        if (ok) {
            result = All(*opened.reader, L"", to);
        }
        Check(ok && result.status == Status::Ok && result.files > 0 &&
                  result.problems.empty(),
              std::wstring(name) + L": " + std::to_wstring(result.files) +
                  L" files");
    }
    {
        Opened opened = OpenOne(rars / "rar5-psw.rar");
        fs::path to;
        Check(opened.status == Status::Ok &&
                  All(*opened.reader, L"", to).status == Status::NeedPassword &&
                  All(*opened.reader, L"wrong", to).status ==
                      Status::WrongPassword &&
                  All(*opened.reader, L"password", to).files > 0,
              L"a RAR with a password");
        Check(OpenOne(rars / "rar5-hpsw.rar").status == Status::NeedPassword &&
                  OpenOne(rars / "rar5-hpsw.rar", L"wrong").status ==
                      Status::WrongPassword &&
                  OpenOne(rars / "rar5-hpsw.rar", L"password").status ==
                      Status::Ok,
              L"a RAR with hidden names");
    }
    for (const wchar_t* name :
         {L"rar5-evil-symlink-traversal.rar", L"rar5-symlink-unix.rar"}) {
        Opened opened = OpenOne(rars / name);
        bool link = false;
        if (opened.reader) {
            for (const Entry& entry : opened.reader->Entries()) {
                link |= entry.link;
            }
        }
        Check(opened.status == Status::Ok && link,
              std::wstring(name) + L": links are recognized");
    }
    if (fs::exists(rars / "rar5-vols.part1.rar")) {
        for (const wchar_t* name : {L"rar3-vols.part1.rar", L"rar5-vols.part1.rar"}) {
            Opened opened = OpenOne(rars / name);
            fs::path to;
            Check(opened.status == Status::Ok &&
                      All(*opened.reader, L"", to).status == Status::Ok &&
                      !Contents(to).empty(),
                  std::wstring(name) + L" in several pieces");
        }
    }
    {
        Opened opened = OpenOne(made / "evil.zip");
        fs::path to;
        Extracted result = All(*opened.reader, L"", to);
        size_t outside = 0;
        for (const auto& item : fs::directory_iterator(out)) {
            outside += !item.is_directory();
        }
        auto inside = Contents(to);
        Check(result.status == Status::Ok && result.files == 9 && outside == 0 &&
                  !fs::exists(made / "outside.txt") &&
                  !fs::exists(L"C:\\Windows\\through.txt") &&
                  inside.count(L"outside.txt") && inside.count(L"C_\\drive.txt") &&
                  inside.count(L"_nul.txt") &&
                  inside.count(L"stream.txt_hidden") &&
                  inside.count(L"dots_\\x.txt"),
              L"an archive that tries to get out: " +
                  std::to_wstring(result.files) + L" files");
    }
    {
        Status cut = OpenOne(made / "cut.7z").status;
        Status text = OpenOne(made / "text.zip").status;
        Check(cut == Status::NotArchive && text == Status::NotArchive &&
                  OpenOne(made / "none.zip").status == Status::NotFound,
              L"half an archive, no archive, and nothing: " +
                  std::to_wstring(static_cast<int>(cut)) + L" " +
                  std::to_wstring(static_cast<int>(text)));
        Opened opened = OpenOne(made / "broken.zip");
        fs::path to;
        Extracted result = All(*opened.reader, L"", to);
        Check(result.status == Status::Ok && result.files == 3 &&
                  result.problems.size() == 1 &&
                  result.problems[0].why == Status::Damaged &&
                  !fs::exists(to / "photos" / "beach.bin"),
              L"one damaged file, and the others are fine");
    }
    {
        Opened opened = OpenOne(made / "plain.zip");
        fs::path to;
        Extracted result = All(*opened.reader, L"", to, "[ZoneTransfer]\r\nZoneId=3\r\n");
        std::ifstream mark(
            fs::path((to / "readme.txt").wstring() + L":Zone.Identifier"));
        std::string line;
        std::getline(mark, line);
        Check(result.files == 4 && line.rfind("[ZoneTransfer]", 0) == 0,
              L"files from a download are marked too");
        int calls = 0;
        result = All(*opened.reader, L"", to, "",
                     [&](uint64_t, uint64_t) { return ++calls < 3; });
        Check(result.status == Status::Cancelled, L"stopping");
        fs::path same;
        All(*opened.reader, L"", same);
        std::vector<Want> again = {{opened.reader->Entries()[0].index, L""}};
        for (const Entry& entry : opened.reader->Entries()) {
            if (entry.path == L"readme.txt") {
                again = {{entry.index, (same / "readme.txt").wstring()}};
            }
        }
        result = opened.reader->Extract(again, L"", "", nullptr);
        Check(result.files == 0 && result.problems.size() == 1 &&
                  result.problems[0].why == Status::CantWrite,
              L"never over a file that's there");
        Check(fs::remove(made / "plain.zip"),
              L"the archive can be deleted while it's open");
    }
    std::printf(failures ? "%d tests FAILED\n" : "all tests passed\n", failures);
    return failures != 0;
}
