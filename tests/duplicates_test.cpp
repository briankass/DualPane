// Tests src/duplicates.h with files it makes in a temporary folder.
#include "../src/duplicates.h"

#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace duplicates;

int failures = 0;

void Check(bool ok, const char* what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    fflush(stdout);
    failures += !ok;
}

Item Make(const fs::path& path, const std::string& contents) {
    std::ofstream(path, std::ios::binary) << contents;
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data);
    return {path.wstring(), contents.size(),
            (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                data.ftLastWriteTime.dwLowDateTime,
            data.dwFileAttributes};
}

int wmain() {
    fs::path folder =
        fs::temp_directory_path() /
        (L"duplicates_test_" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(folder / L"sub");
    std::atomic<bool> cancel{false};

    std::string big(3000000, 'x');
    for (size_t i = 0; i < big.size(); i++) {
        big[i] = static_cast<char>(i * 31 + i / 251);
    }
    std::string middle = big;  // Only different where the ends don't show it
    middle[1500000] ^= 1;
    std::string tail = big;
    tail.back() ^= 1;

    std::vector<Item> items = {
        Make(folder / L"small1.txt", "hello"),
        Make(folder / L"small2.txt", "hello"),
        Make(folder / L"sub" / L"small3.txt", "hello"),
        Make(folder / L"other.txt", "world"),
        Make(folder / L"empty1", ""),
        Make(folder / L"empty2", ""),
        Make(folder / L"big1", big),
        Make(folder / L"big2", big),
        Make(folder / L"middle", middle),
        Make(folder / L"tail", tail),
        Make(folder / L"alone", "nothing like it"),
    };
    Item online = Make(folder / L"online", "hello");
    online.attributes |= 0x00400000;
    items.push_back(online);
    CreateHardLinkW((folder / L"link").c_str(), (folder / L"other.txt").c_str(),
                    nullptr);
    Item link = items[3];
    link.path = (folder / L"link").wstring();
    items.push_back(link);
    Item missing = items[0];
    missing.path = (folder / L"missing").wstring();
    items.push_back(missing);

    uint64_t total = 0, done = 0;
    Progress progress{[&](uint64_t n) { total = n; },
                      [&](uint64_t n) { done += n; }};
    Result result = Find(items, cancel, progress);
    Check(result.groups.size() == 2, "two groups");
    Check(result.groups.size() == 2 && result.groups[0].size == big.size() &&
              result.groups[0].files.size() == 2,
          "the big files come first, without the ones that differ");
    Check(result.groups.size() == 2 && result.groups[1].files.size() == 3,
          "three small ones, also in another folder");
    Check(result.onlineOnly == 1, "online-only files are left out");
    Check(result.unreadable == 1, "a file that is gone is counted");
    Check(total > 0 && total == done, "progress ends at 100%");

    if (result.groups.size() == 2) {
        std::vector<std::vector<bool>> chosen = {{false, true},
                                                 {true, true, false}};
        {
            std::vector<std::unique_ptr<Keeper>> keepers;
            std::vector<Item> safe =
                SafeToDelete(result.groups, chosen, keepers);
            Check(safe.size() == 3 && keepers.size() == 2,
                  "chosen copies can go");
            Check(!DeleteFileW(result.groups[0].files[0].path.c_str()) &&
                      GetLastError() == ERROR_SHARING_VIOLATION,
                  "the one that stays can't be deleted meanwhile");
            Check(DeleteFileW(result.groups[0].files[1].path.c_str()),
                  "its copy can");
        }
        {
            std::vector<std::unique_ptr<Keeper>> keepers;
            Check(SafeToDelete(result.groups, {{true, true}, {true, true, true}},
                               keepers)
                      .empty(),
                  "never every copy");
        }
        {
            // The only one that would stay changes after the check.
            std::ofstream(result.groups[1].files[2].path.c_str()) << "changed";
            std::vector<std::unique_ptr<Keeper>> keepers;
            Check(SafeToDelete(result.groups, {{false, false}, chosen[1]},
                               keepers)
                      .empty(),
                  "nothing goes if the last copy has changed");
            Check(SafeToDelete(result.groups,
                               {{false, false}, {true, false, false}}, keepers)
                          .size() == 1,
                  "but another copy is just as good");
        }
    }

    // The Recycle Bin (not in Wine, which can't do this).
    if (!GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        Item copy = Make(folder / L"recycle me", "recycled");
        Item other = Make(folder / L"delete me", "deleted");
        Item held = Make(folder / L"held", "held");
        Check(HasRecycleBin(copy.path), "this disk has a Recycle Bin");
        Check(!HasRecycleBin(L"\\\\server\\share\\file"), "a server hasn't");
        SHQUERYRBINFO before = {sizeof(before)}, after = {sizeof(after)};
        std::wstring root = copy.path.substr(0, 3);
        SHQueryRecycleBinW(root.c_str(), &before);
        {
            Keeper keeper(held);
            Check(keeper.Ok(), "a file can be kept");
            DeleteFiles(nullptr, {copy.path}, true);
        }
        SHQueryRecycleBinW(root.c_str(), &after);
        Check(IsGone(copy.path), "a copy is removed");
        Check(after.i64NumItems == before.i64NumItems + 1,
              "and is in the Recycle Bin");
        DeleteFiles(nullptr, {other.path}, false);
        SHQueryRecycleBinW(root.c_str(), &before);
        Check(IsGone(other.path) && before.i64NumItems == after.i64NumItems,
              "deleting for good doesn't use it");
        Check(!IsGone(held.path), "the others are still there");
    }

    cancel = true;
    Check(Find(items, cancel, {}).groups.empty(), "it can be cancelled");

    std::wstring root = folder.wstring();
    std::wstring sub = (folder / L"sub").wstring();
    Check(SeparateFolders({root, sub}) == std::vector<std::wstring>{root},
          "a folder inside another isn't searched twice");
    Check(SeparateFolders({sub, root}) == std::vector<std::wstring>{root},
          "in either order");
    Check(SeparateFolders({root, root + L"\\"}).size() == 1, "or the same one");
    Check(!IsWithin(L"C:\\ab", L"C:\\a") && IsWithin(L"c:\\A\\b", L"C:\\a") &&
              IsWithin(L"C:\\a", L"C:\\"),
          "folders with similar names are separate");

    fs::remove_all(folder);
    printf("%d failed\n", failures);
    return failures != 0;
}
