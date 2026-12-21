// Tests src/photo_dates.h. Runs anywhere.
#include "../src/photo_dates.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace photodates;

int failures = 0;

void Check(bool ok, const std::string& what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what.c_str());
    failures += !ok;
}

std::string Narrow(const std::wstring& text) {
    return std::string(text.begin(), text.end());
}

void Name(const std::wstring& name, Date expected, bool expectedUtc = false) {
    Date date;
    bool utc = false;
    bool found = NameDate(name, 2027, date, utc);
    Check(found && date == expected && utc == expectedUtc,
          "date in " + Narrow(name));
}

void NoName(const std::wstring& name) {
    Date date;
    bool utc = false;
    Check(!NameDate(name, 2027, date, utc), "no date in " + Narrow(name));
}

// A small JPEG with an Exif block that has only the given dates.
std::vector<uint8_t> Jpeg(bool little, const std::string& taken,
                          uint16_t tag = 0x9003) {
    std::vector<uint8_t> tiff;
    auto put16 = [&](uint32_t v) {
        if (little) {
            tiff.push_back(v & 0xFF);
            tiff.push_back(v >> 8 & 0xFF);
        } else {
            tiff.push_back(v >> 8 & 0xFF);
            tiff.push_back(v & 0xFF);
        }
    };
    auto put32 = [&](uint32_t v) {
        put16(little ? v & 0xFFFF : v >> 16);
        put16(little ? v >> 16 : v & 0xFFFF);
    };
    tiff.push_back(little ? 'I' : 'M');
    tiff.push_back(little ? 'I' : 'M');
    put16(42);
    put32(8);
    put16(1);  // One entry: where the Exif directory is
    put16(0x8769), put16(4), put32(1), put32(26);
    put32(0);
    put16(1);  // At 26: the date
    put16(tag), put16(2), put32(20), put32(44);
    put32(0);
    for (char c : taken) {  // At 44
        tiff.push_back(static_cast<uint8_t>(c));
    }
    tiff.push_back(0);
    std::vector<uint8_t> file = {0xFF, 0xD8, 0xFF, 0xE0, 0, 4, 1, 2,
                                 0xFF, 0xE1};
    size_t length = tiff.size() + 8;
    file.push_back(length >> 8 & 0xFF);
    file.push_back(length & 0xFF);
    for (char c : {'E', 'x', 'i', 'f', '\0', '\0'}) {
        file.push_back(static_cast<uint8_t>(c));
    }
    file.insert(file.end(), tiff.begin(), tiff.end());
    file.insert(file.end(), {0xFF, 0xDA, 0, 2, 1, 2, 3, 0xFF, 0xD9});
    return file;
}

int main() {
    Name(L"PXL_20261218_025727899.jpg", {2026, 12, 18, 2, 57, 27}, true);
    Name(L"PXL_20261218_025727899 (2).jpg", {2026, 12, 18, 2, 57, 27}, true);
    Name(L"PXL_20261218_025727899.MP.jpg", {2026, 12, 18, 2, 57, 27}, true);
    Name(L"IMG_20261217_215727.jpg", {2026, 12, 17, 21, 57, 27});
    Name(L"20261217_215727.jpg", {2026, 12, 17, 21, 57, 27});
    Name(L"20261217215727.jpg", {2026, 12, 17, 21, 57, 27});
    Name(L"IMG-20261217-WA0003.jpg", {2026, 12, 17});
    Name(L"Screenshot 2026-12-17 215727.png", {2026, 12, 17, 21, 57, 27});
    Name(L"Screenshot_20261217-215727.png", {2026, 12, 17, 21, 57, 27});
    Name(L"2026-12-17 21.57.27.jpg", {2026, 12, 17, 21, 57, 27});
    Name(L"WhatsApp Image 2026-12-17 at 21.57.27.jpeg",
         {2026, 12, 17, 21, 57, 27});
    Name(L"party 2024-02-29.mov", {2024, 2, 29});
    Name(L"FB_IMG_1766012345678.jpg", {2025, 12, 17, 22, 59, 5}, true);
    NoName(L"images (2).jpg");
    NoName(L"IMG_1234.jpg");
    NoName(L"party 2023-02-29.mov");
    NoName(L"IMG_20261301_101010.jpg");
    NoName(L"120261217.jpg");
    NoName(L"2026121799999.jpg");
    NoName(L"received_123456789012345.jpeg");
    NoName(L"20991217_101010.jpg");
    NoName(L"1920-1080-20.jpg");
    NoName(L"Gemini_Generated_Image_30a9.png");
    NoName(L"");

    Date date;
    for (bool little : {true, false}) {
        std::string order = little ? " (little endian)" : " (big endian)";
        auto file = Jpeg(little, "2026:12:17 21:57:27");
        Check(JpegDateTaken(file.data(), file.size(), date) &&
                  date == Date{2026, 12, 17, 21, 57, 27},
              "date taken" + order);
        file = Jpeg(little, "2020:01:02 03:04:05", 0x9004);
        Check(JpegDateTaken(file.data(), file.size(), date) &&
                  date == Date{2020, 1, 2, 3, 4, 5},
              "date digitized" + order);
        file = Jpeg(little, "0000:00:00 00:00:00");
        Check(!JpegDateTaken(file.data(), file.size(), date),
              "an empty date" + order);
        file = Jpeg(little, "    :  :     :  :  ");
        Check(!JpegDateTaken(file.data(), file.size(), date),
              "a blank date" + order);
    }

    // Damaged files: every length, and every byte changed, must be safe.
    auto file = Jpeg(true, "2026:12:17 21:57:27");
    for (size_t size = 0; size <= file.size(); size++) {
        std::vector<uint8_t> part(file.begin(), file.begin() + size);
        JpegDateTaken(part.data(), part.size(), date);
    }
    for (size_t i = 0; i < file.size(); i++) {
        for (int value = 0; value < 256; value++) {
            std::vector<uint8_t> copy = file;
            copy[i] = static_cast<uint8_t>(value);
            JpegDateTaken(copy.data(), copy.size(), date);
        }
    }
    Check(true, "damaged files");

    Check(DateFromSeconds(0) == Date{1970, 1, 1} &&
              DateFromSeconds(951782400) == Date{2000, 2, 29} &&
              DateFromSeconds(DaysFromDate(2026, 12, 17) * 86400 + 5) ==
                  Date{2026, 12, 17, 0, 0, 5},
          "days and dates");

    Date day = {2026, 3, 7, 1, 2, 3};
    Check(FolderFor(day, Layout::YearMonth, L"March") == L"2026\\March",
          "year, month");
    Check(FolderFor(day, Layout::YearNumberMonth, L"March") ==
              L"2026\\03 March",
          "year, numbered month");
    Check(FolderFor(day, Layout::Month, L"March") == L"2026-03", "month");
    Check(FolderFor(day, Layout::Day, L"March") == L"2026\\2026-03-07", "day");
    Check(FolderFor(day, Layout::Year, L"March") == L"2026", "year");
    Check(KindOf(L".heic") == Kind::Picture && KindOf(L".mp4") == Kind::Video &&
              KindOf(L".pdf") == Kind::Other,
          "kinds of files");

    printf("%d failed\n", failures);
    return failures != 0;
}
