// Tests src/folder_sizes.h with files it makes in a temporary folder.
#include "../src/folder_sizes.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace foldersizes;

int failures = 0;

void Check(bool ok, const char* what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    fflush(stdout);
    failures += !ok;
}

void Make(const fs::path& path, size_t size) {
    std::ofstream(path, std::ios::binary) << std::string(size, 'x');
}

int wmain() {
    fs::path root =
        fs::temp_directory_path() /
        (L"folder_sizes_test_" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(root / L"a" / L"deep");
    fs::create_directories(root / L"b");
    fs::create_directories(root / L"empty");
    Make(root / L"top", 10);
    Make(root / L"a" / L"one", 200);
    Make(root / L"a" / L"deep" / L"two", 3000);
    Make(root / L"b" / L"hidden", 40000);
    SetFileAttributesW((root / L"b" / L"hidden").c_str(),
                       FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    std::atomic<bool> cancel{false};

    uint64_t seen = 0;
    Tree tree = Measure({root.wstring()}, {}, cancel,
                        [&](uint64_t n) { seen += n; });
    Check(tree[0].size == 43210, "everything is added up, also hidden files");
    Check(tree[0].files == 4 && tree[0].folders == 4, "and counted");
    Check(seen == 4, "progress counts the files");
    Check(tree[0].children.size() == 3, "three folders inside");
    for (int child : tree[0].children) {
        if (tree[child].path == (root / L"a").wstring()) {
            Check(tree[child].size == 3200 && tree[child].folders == 1 &&
                      tree[child].children.size() == 1,
                  "each folder has its own size");
        }
    }

    Tree some = Measure({(root / L"a").wstring(), (root / L"b").wstring()},
                        {{(root / L"top").wstring(), 10, false},
                         {L"cloud", 0, true}},
                        cancel, nullptr);
    Check(some[0].path.empty() && some[0].size == 43210 &&
              some[0].files == 5 && some[0].folders == 3 &&
              some[0].onlineOnly == 1,
          "a selection is added up");
    Check(Measure({(root / L"not there").wstring()}, {}, cancel, nullptr)[0]
                  .unreadable == 1,
          "a folder that can't be read is counted");

    // Deeper than the 260 characters Windows used to allow.
    std::wstring deep = L"\\\\?\\" + (root / L"empty").wstring();
    for (int i = 0; i < 6; i++) {
        deep += L"\\" + std::wstring(60, L'n');
        CreateDirectoryW(deep.c_str(), nullptr);
    }
    HANDLE file = CreateFileW((deep + L"\\file").c_str(), GENERIC_WRITE, 0,
                              nullptr, CREATE_NEW, 0, nullptr);
    DWORD written = 0;
    WriteFile(file, "12345", 5, &written, nullptr);
    CloseHandle(file);
    Check(Measure({(root / L"empty").wstring()}, {}, cancel, nullptr)[0].size ==
              5,
          "long paths work");
    DeleteFileW((deep + L"\\file").c_str());
    for (int i = 0; i < 6; i++) {
        RemoveDirectoryW(deep.c_str());
        deep.resize(deep.find_last_of(L'\\'));
    }
    Make(root / L"empty" / L"five", 5);

    if (!GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) {
        std::wstring command = L"cmd /c mklink /J \"" +
                               (root / L"b" / L"link").wstring() + L"\" \"" +
                               root.wstring() + L"\" >nul";
        _wsystem(command.c_str());
        Check(GetFileAttributesW((root / L"b" / L"link").c_str()) !=
                  INVALID_FILE_ATTRIBUTES,
              "a link back to the start can be made");
        Check(Measure({root.wstring()}, {}, cancel, nullptr)[0].size == 43215,
              "and isn't followed");
        RemoveDirectoryW((root / L"b" / L"link").c_str());
    }
    cancel = true;
    Check(Measure({root.wstring()}, {}, cancel, nullptr).size() == 1,
          "it can be cancelled");

    SetFileAttributesW((root / L"b" / L"hidden").c_str(),
                       FILE_ATTRIBUTE_NORMAL);
    fs::remove_all(root);
    printf("%d failed\n", failures);
    return failures != 0;
}
