// Opens, combines and changes the PDFs that make_pdfs.py made; check_pdfs.py
// then looks at the new ones. Usage: pdf_engine_test folder
#include "../src/pdf_engine.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace pdf;

static int failures = 0;

static void Check(bool ok, const char* what) {
    if (!ok) {
        failures++;
        printf("FAILED: %s\n", what);
    }
}

static std::string Read(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

int main(int, char** arguments) {
    std::string folder = std::string(arguments[1]) + "/";
    auto there = [&](const char* name) {
        return std::filesystem::exists(folder + name);
    };
    Info info;
    Check(Open(folder + "guide.pdf", "", info) == Status::Ok &&
              info.pages.size() == 6 && !info.encrypted && !info.isSigned,
          "guide");
    Check(info.pages.size() == 6 && info.pages[0].width == 612 &&
              info.pages[4].width == 792 && info.pages[4].height == 612,
          "turned page");
    std::string plan = folder + "pl\u00e4n @ 1-z \u65e5.pdf";
    Check(Open(plan, "", info) == Status::Ok && info.pages.size() == 2, "name");
    std::string locked = folder + "locked.pdf";
    Check(Open(locked, "", info) == Status::NeedPassword, "needs one");
    Check(Open(locked, "secret", info) == Status::NeedPassword, "wrong one");
    Check(Open(locked, "s\u00e9cret", info) == Status::Ok && info.encrypted,
          "right one");
    std::string bytes;
    Check(Unlock(locked, "secret", bytes) == Status::NeedPassword && bytes.empty(),
          "not unlocked");
    Check(Unlock(locked, "s\u00e9cret", bytes) == Status::Ok &&
              bytes.rfind("%PDF-", 0) == 0 &&
              bytes.find("/Encrypt") == std::string::npos,
          "unlocked");
    Check(Open(folder + "old.pdf", "old", info) == Status::Ok && info.encrypted,
          "old kind");
    Check(Open(folder + "rules.pdf", "", info) == Status::Ok && info.encrypted,
          "only rules");
    Check(Open(folder + "form.pdf", "", info) == Status::Ok && info.isSigned,
          "signed");
    Check(Open(folder + "cut.pdf", "", info) == Status::Ok &&
              info.pages.size() == 6,
          "mended");
    Check(Open(folder + "not.pdf", "", info) == Status::Damaged, "not a PDF");
    Check(Open(folder + "empty.pdf", "", info) == Status::Damaged, "empty");
    Check(Open(folder + "none.pdf", "", info) == Status::CantRead, "not there");

    std::vector<Source> sources = {{folder + "guide.pdf", "", false},
                                   {plan, "", false},
                                   {locked, "s\u00e9cret", true},
                                   {folder + "form.pdf", "", false},
                                   {folder + "old.pdf", "old", true},
                                   {folder + "rules.pdf", "", true}};
    int last = -1;
    int calls = 0;
    auto hear = [&](int percent) {
        Check(percent >= last || percent == 0, "progress goes up");
        last = percent;
        calls++;
        return true;
    };
    // Mixed, in another order, and turned
    Check(Save(sources,
               {{1, 1, 0}, {0, 2, 90}, {0, 0, 0}, {1, 0, 180}, {3, 1, 0}, {0, 4, 90}},
               -1, folder + "out_mixed.pdf", hear) == Status::Ok && calls > 2,
          "mixed");
    Check(Save(sources, {{0, 0, 0}, {0, 3, 270}, {0, 2, 0}, {0, 4, 0}}, 0,
               folder + "out_edited.pdf", hear) == Status::Ok,
          "edited");
    Check(Save(sources, {{0, 5, 0}}, 0, folder + "out_last.pdf", nullptr) ==
              Status::Ok,
          "last page");
    Check(Save(sources, {{2, 2, 0}, {2, 0, 0}}, 2, folder + "out_locked.pdf",
               hear) == Status::Ok,
          "keeps its password");
    Check(Save(sources, {{0, 0, 0}, {2, 1, 0}}, 0, folder + "out_locked2.pdf",
               hear) == Status::Ok,
          "gets a password");
    Check(Save(sources, {{2, 1, 0}}, -1, folder + "out_locked3.pdf", hear) ==
              Status::Ok,
          "taken out, with the password");
    Check(Save(sources, {{4, 1, 0}, {0, 1, 0}}, -1, folder + "out_old.pdf",
               hear) == Status::Ok,
          "old password");
    Check(Save(sources, {{5, 1, 0}}, 5, folder + "out_rules.pdf", hear) ==
              Status::Ok,
          "keeps the rules");
    Check(Save(sources, {{3, 1, 90}, {3, 0, 0}}, 3, folder + "out_form.pdf",
               hear) == Status::Ok,
          "form");

    Check(Save(sources, {{0, 0, 0}}, 0, folder + "out_stopped.pdf",
               [](int percent) { return percent < 1; }) == Status::Cancelled &&
              !there("out_stopped.pdf"),
          "cancelled");
    Check(Save(sources, {{0, 0, 0}}, 0, folder + "no folder/out.pdf", hear) ==
              Status::CantWrite,
          "nowhere to write");
    sources[1].path = folder + "none.pdf";
    Check(Save(sources, {{1, 0, 0}}, -1, folder + "out_none.pdf", hear) ==
                  Status::CantRead &&
              !there("out_none.pdf"),
          "gone meanwhile");

    for (int i = 1; i <= 8; i++) {
        std::string number = std::to_string(i);
        Picture picture;
        picture.orientation = i;
        bool taken = TakeJpeg(Read(folder + "photo" + number + ".jpg"), picture);
        Check(taken && picture.width == 400 && picture.height == 200 &&
                  picture.data.find("SecretCamera") == std::string::npos,
              "photo");
        Check(MakePicturePage(picture, folder + "out_photo" + number + ".pdf") ==
                  Status::Ok,
              "photo's page");
    }
    Picture picture;
    Check(TakeJpeg(Read(folder + "gray.jpg"), picture) && picture.colors == 1 &&
              MakePicturePage(picture, folder + "out_gray.pdf") == Status::Ok,
          "gray");
    Check(TakeJpeg(Read(folder + "progressive.jpg"), picture) &&
              MakePicturePage(picture, folder + "out_progressive.pdf") ==
                  Status::Ok,
          "progressive");
    Check(!TakeJpeg(Read(folder + "cmyk.jpg"), picture), "for printing");
    Check(!TakeJpeg(Read(folder + "guide.pdf"), picture) &&
              !TakeJpeg("", picture) &&
              !TakeJpeg(Read(folder + "gray.jpg").substr(0, 100), picture),
          "not a JPEG");
    Picture plain;
    plain.width = 100;
    plain.height = 20000;
    for (int i = 0; i < plain.width * plain.height; i++) {
        plain.data += "\xff\x80\x10";
    }
    Check(MakePicturePage(plain, folder + "out_tall.pdf") == Status::Ok, "tall");
    std::vector<Source> pictures = {{folder + "out_photo6.pdf", "", false},
                                    {folder + "out_tall.pdf", "", false}};
    Check(Save(pictures, {{0, 0, 90}, {1, 0, 0}}, -1,
               folder + "out_pictures.pdf", hear) == Status::Ok,
          "pictures");
    printf(failures ? "%d failed\n" : "all tests passed\n", failures);
    return failures != 0;
}
