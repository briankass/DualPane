// Tests for src/folder_cleanup.h.
//   g++ -std=c++20 -o t tests/folder_cleanup_test.cpp && ./t
#include <cstdio>
#include <map>

#include "../src/folder_cleanup.h"

using namespace cleanup;

int failures = 0;

void Check(bool ok, const char* what) {
    if (!ok) {
        printf("FAILED: %s\n", what);
        failures++;
    }
}

archive::Entry File(const wchar_t* path, uint64_t size) {
    archive::Entry entry;
    entry.path = path;
    entry.size = size;
    entry.sizeKnown = true;
    entry.crcKnown = true;
    return entry;
}

archive::Entry Folder(const wchar_t* path) {
    archive::Entry entry;
    entry.path = path;
    entry.folder = true;
    return entry;
}

int main() {
    Check(IsUnfinishedDownload(L"movie.mp4.crdownload"), "Chrome's");
    Check(IsUnfinishedDownload(L"Movie.PART"), "Firefox's, any case");
    Check(!IsUnfinishedDownload(L"part"), "only the name");
    Check(!IsUnfinishedDownload(L"part.txt"), "a text");

    Check(IsScreenshot(L"Screenshot 2026-12-31 093752.png"), "Windows'");
    Check(IsScreenshot(L"screenshot (3).PNG"), "numbered");
    Check(IsScreenshot(L"Screenshot_20261231-093752_Maps.jpg"), "a phone's");
    Check(IsScreenshot(L"Screen Shot 2026-12-31.png"), "a Mac's");
    Check(!IsScreenshot(L"wallpaper_1.jpg"), "another picture");
    Check(!IsScreenshot(L"screenshots.zip"), "not a picture");
    Check(!IsScreenshot(L"my screenshot.png"), "a name someone gave it");
    Check(!IsScreenshot(L""), "no name");

    Check(IsInstaller(L"node.msi", L""), "msi");
    Check(IsInstaller(L"ChromeSetup.exe", L""), "setup in the name");
    Check(IsInstaller(L"install_tool.EXE", L""), "install in the name");
    Check(IsInstaller(L"vlc-3.0.exe", L"VLC Installer"), "says so itself");
    Check(!IsInstaller(L"DualPane.exe", L"DualPane"), "a program");
    Check(!IsInstaller(L"tool-portable.exe", L"Tool setup"), "portable");
    Check(!IsInstaller(L"uninstall.exe", L""), "uninstaller");
    Check(!IsInstaller(L"InstalledFonts.exe", L""), "installed");
    Check(!IsInstaller(L"setup.txt", L""), "a text about setup");
    Check(!IsInstaller(L"setup", L""), "no extension");

    Check(IsCopyName(L"beach (1).jpg"), "(1)");
    Check(IsCopyName(L"beach (12)"), "(12), no extension");
    Check(IsCopyName(L"beach - Copy (2).jpg"), "- Copy (2)");
    Check(!IsCopyName(L"beach (old).jpg"), "(old)");
    Check(!IsCopyName(L"beach ().jpg"), "()");
    Check(!IsCopyName(L"(1).jpg"), "only a number");
    Check(!IsCopyName(L""), "nothing");

    Check(KeepOf({{L"beach (1).jpg", 1}, {L"beach.jpg", 9}}) == 1,
          "the one without a number stays, also if newer");
    Check(KeepOf({{L"a (1).jpg", 1}, {L"a long name.jpg", 9}}) == 1,
          "also if its name is longer");
    Check(KeepOf({{L"abc.jpg", 1}, {L"ab.jpg", 9}}) == 1, "the shorter name");
    Check(KeepOf({{L"ab.jpg", 5}, {L"cd.jpg", 3}}) == 1, "the older one");

    Check(AgeOf(5, 9, 10) == 1 && AgeOf(9, 5, 10) == 1, "the newer time");
    Check(AgeOf(20, 5, 10) == 0, "in the future");

    Check(CanBeUnpacked(L"trip.ZIP") && CanBeUnpacked(L"a.7z"), "archives");
    Check(!CanBeUnpacked(L"a.part1.rar"), "in pieces");
    Check(!CanBeUnpacked(L"a.zip.001") && !CanBeUnpacked(L"a.gz"), "others");

    std::map<std::wstring, uint64_t> disk = {{L"a.txt", 3}, {L"in\\b.txt", 4}};
    auto same = [&](const archive::Entry& entry) {
        auto found = disk.find(entry.path);
        return found != disk.end() && found->second == entry.size;
    };
    Check(IsUnpacked({File(L"a.txt", 3), Folder(L"in"), File(L"in\\b.txt", 4)},
                     same),
          "all there");
    Check(!IsUnpacked({File(L"a.txt", 3), File(L"c.txt", 1)}, same),
          "one missing");
    Check(!IsUnpacked({File(L"a.txt", 5)}, same), "another size");
    Check(!IsUnpacked({Folder(L"in")}, same), "only folders");
    Check(!IsUnpacked({}, same), "empty");
    archive::Entry link = File(L"a.txt", 3);
    link.link = true;
    Check(!IsUnpacked({File(L"a.txt", 3), link}, same), "a link");
    archive::Entry unknown = File(L"a.txt", 3);
    unknown.sizeKnown = false;
    Check(!IsUnpacked({unknown}, same), "size not known");
    unknown = File(L"a.txt", 3);
    unknown.crcKnown = false;
    Check(!IsUnpacked({unknown}, same), "nothing to compare with");

    Check(OnlyFolder({Folder(L"Trip"), File(L"trip\\a.txt", 1)}) == L"Trip",
          "one folder");
    Check(OnlyFolder({File(L"Trip\\a.txt", 1), File(L"b.txt", 1)}).empty(),
          "a file next to it");
    Check(OnlyFolder({File(L"A\\a.txt", 1), File(L"B\\b.txt", 1)}).empty(),
          "two folders");

    Check(IsProgramPart(L"Core.DLL") && IsProgramPart(L".git"), "a program's");
    Check(!IsProgramPart(L"a.exe") && !IsProgramPart(L"dll"), "not a program's");

    Check(PlaceOf(L"a.JPG") == Place::Pictures, "picture");
    Check(PlaceOf(L"a.mp4") == Place::Videos, "video");
    Check(PlaceOf(L"a.flac") == Place::Music, "music");
    Check(PlaceOf(L"a.pdf") == Place::Documents, "document");
    Check(PlaceOf(L"a.tar.gz") == Place::Archives, "archive");
    Check(PlaceOf(L"a.exe") == Place::Other && PlaceOf(L"a") == Place::Other,
          "the rest");

    printf(failures ? "%d FAILED\n" : "all tests passed\n", failures);
    return failures != 0;
}
