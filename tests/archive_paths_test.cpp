// Checks the names and folders of archives.
#include "../src/archive_paths.h"

#include <cstdio>

using namespace archive;

int failures = 0;

void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    failures += !ok;
}

Entry File(const wchar_t* raw, uint64_t size = 1) {
    Entry entry;
    entry.path = SafePath(raw);
    entry.size = size;
    return entry;
}

Entry Folder(const wchar_t* raw) {
    Entry entry = File(raw, 0);
    entry.folder = true;
    entry.modified = 5;
    return entry;
}

int main() {
    Check(SafePath(L"a/b/c.txt") == L"a\\b\\c.txt", "slashes");
    Check(SafePath(L"../../Windows/x.dll") == L"Windows\\x.dll" &&
              SafePath(L"a/../../../b") == L"a\\b" && SafePath(L"..") == L"" &&
              SafePath(L"..\\..\\a") == L"a" && SafePath(L"./a//b/") == L"a\\b",
          "no way out of the folder");
    Check(SafePath(L"/etc/passwd") == L"etc\\passwd" &&
              SafePath(L"C:\\Windows\\a") == L"C_\\Windows\\a" &&
              SafePath(L"\\\\server\\share\\a") == L"server\\share\\a" &&
              SafePath(L"\\\\?\\C:\\a") == L"_\\C_\\a",
          "drives and servers");
    Check(SafePath(L"a.txt:hidden") == L"a.txt_hidden" &&
              SafePath(L"a?b*c|d<e>f\"g\th") == L"a_b_c_d_e_f_g_h",
          "characters Windows doesn't take");
    Check(SafeName(L"a.") == L"a_" && SafeName(L"a ") == L"a_" &&
              SafeName(L"...") == L"___",
          "dots and spaces at the end");
    Check(SafePath(L".. /x").find(L"..\\") == std::wstring::npos &&
              SafePath(L".. /x").find(L".. ") == std::wstring::npos,
          "dots with a space don't lead out either");
    Check(SafeName(L"NUL") == L"_NUL" && SafeName(L"com1.txt") == L"_com1.txt" &&
              SafeName(L"con .a") == L"_con .a" && SafeName(L"console") == L"console" &&
              SafeName(L"com10") == L"com10",
          "names of devices");
    Check(SafeName(std::wstring(400, L'x') + L".jpeg").size() == 240 &&
              EndsWith(SafeName(std::wstring(400, L'x') + L".jpeg"), L".jpeg"),
          "long names keep their extension");
    Check(SafeName(L"photo\x202Egpj.exe") == L"photo_gpj.exe",
          "names that are written backwards");

    Check(IsArchiveName(L"a.zip") && IsArchiveName(L"A.7Z") &&
              IsArchiveName(L"b.tar.gz") && IsArchiveName(L"b.7z.001") &&
              IsArchiveName(L"x.part2.rar") && !IsArchiveName(L".zip") &&
              !IsArchiveName(L"a.docx") && !IsArchiveName(L"a.001") &&
              !IsArchiveName(L"zip"),
          "what is an archive");
    Check(ArchiveStem(L"photos.tar.gz") == L"photos" &&
              ArchiveStem(L"photos.ZIP") == L"photos" &&
              ArchiveStem(L"a.b.7z.001") == L"a.b" &&
              ArchiveStem(L"trip.part01.rar") == L"trip" &&
              ArchiveStem(L"nul.zip") == L"_nul",
          "the folder for it");
    Check(FirstPieceName(L"a.part3.rar") == L"a.part1.rar" &&
              FirstPieceName(L"a.part012.rar") == L"a.part001.rar" &&
              FirstPieceName(L"a.part1.rar") == L"a.part1.rar" &&
              FirstPieceName(L"a.partx.rar") == L"a.partx.rar" &&
              FirstPieceName(L"a.rar") == L"a.rar",
          "the first of several pieces");
    Check(IsPackedTar(L"a.tar.xz") && IsPackedTar(L"a.TGZ") &&
              !IsPackedTar(L"a.gz") && !IsPackedTar(L"a.tar"),
          "a TAR inside");

    {
        Tree tree({File(L"photos/2024/a.jpg", 10), File(L"photos/b.jpg", 5),
                   Folder(L"photos/"), File(L"readme.txt", 2)});
        int photos = tree.Find(L"PHOTOS");
        Check(photos > 0 && tree[photos].folder && tree[photos].size == 15 &&
                  tree[photos].files == 2 && tree[photos].modified == 5 &&
                  tree[photos].children.size() == 2 &&
                  tree[0].children.size() == 2 && tree[0].size == 17 &&
                  tree[0].files == 3,
              "folders that aren't listed, and one that comes later");
        std::vector<int> all;
        tree.Collect(photos, all);
        Check(all.size() == 4, "everything in a folder");
        Check(tree.Find(L"photos\\2024\\a.jpg") > 0 && tree.Find(L"x") == -1 &&
                  tree.Find(L"") == 0,
              "finding things");
    }
    {
        Tree tree({File(L"a.txt"), File(L"A.TXT"), File(L"../a.txt"),
                   File(L"b"), File(L"b/c"), File(L"d/e"), File(L"d")});
        Check(tree.Find(L"a (2).txt") < 0 ? tree.Find(L"A (2).TXT") > 0 : true,
              "a name that's there twice");
        Check(tree.Find(L"a (3).txt") > 0, "and three times");
        int folder = tree.Find(L"b (2)");
        Check(folder > 0 && tree[folder].folder && tree.Find(L"b (2)\\c") > 0 &&
                  tree.Find(L"d (2)") > 0 && !tree[tree.Find(L"d (2)")].folder,
              "a file and a folder with the same name");
    }
    {
        Tree tree({File(L""), File(L"..")});
        Check(tree.size() == 1, "nothing usable");
    }
    Check(NewArchiveName(L" Trip ", L".zip") == L"Trip.zip" &&
              NewArchiveName(L"Trip.ZIP", L".7z") == L"Trip.7z" &&
              NewArchiveName(L"v1.2", L".zip") == L"v1.2.zip" &&
              NewArchiveName(L"Trip.", L".zip") == L"Trip.zip" &&
              NewArchiveName(L"a/b:c", L".zip") == L"a_b_c.zip" &&
              NewArchiveName(L"nul", L".zip") == L"_nul.zip",
          "typed names");
    Check(NewArchiveName(L"  ", L".zip").empty() &&
              NewArchiveName(L"...", L".zip").empty() &&
              NewArchiveName(L" .zip", L".zip") == L".zip.zip",
          "typed names with nothing in them");
    Check(FitsZip(L"") && FitsZip(L"aZ 9~") && !FitsZip(L"\u00E4"),
          "passwords for ZIP");
    Check(NumberedName(L"Trip.zip", 2) == L"Trip (2).zip" &&
              NumberedName(L"Trip", 3) == L"Trip (3)",
          "numbered names");
    Check(DifferentNames({L"a.txt", L"A.txt", L"a (2).txt", L"b", L"a.txt"}) ==
              std::vector<std::wstring>{L"a.txt", L"A (3).txt", L"a (2).txt",
                                        L"b", L"a (4).txt"},
          "the same name from several folders");
    std::printf(failures ? "%d tests FAILED\n" : "all tests passed\n", failures);
    return failures != 0;
}
