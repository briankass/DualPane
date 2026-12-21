// Works out when photos and videos were taken, and which folder they belong
// in when sorted by date. Nothing here needs Windows, so it can be tested
// anywhere; reading the files and the dates Windows knows is in main.cpp.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <string>

namespace photodates {

struct Date {
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;

    bool operator==(const Date&) const = default;
};

inline int DaysInMonth(int year, int month) {
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    return month == 2 && leap ? 29 : days[month - 1];
}

inline bool IsValid(const Date& date) {
    return date.year >= 1826 && date.year <= 2200 && date.month >= 1 &&
           date.month <= 12 && date.day >= 1 &&
           date.day <= DaysInMonth(date.year, date.month) && date.hour >= 0 &&
           date.hour < 24 && date.minute >= 0 && date.minute < 60 &&
           date.second >= 0 && date.second <= 60;
}

////////////////////////////////////////////////////////////////////////////////
// The date a camera writes into a JPEG (Exif). It's the local time where the
// picture was taken, so it's used as it is.

class ExifReader {
   public:
    ExifReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    // `data` starts at the TIFF header ("II" or "MM").
    bool DateTaken(Date& date) {
        if (size_ < 8) {
            return false;
        }
        if (data_[0] == 'I' && data_[1] == 'I') {
            little_ = true;
        } else if (data_[0] != 'M' || data_[1] != 'M') {
            return false;
        }
        uint32_t exif = 0;
        uint32_t at = 0;
        uint32_t count = 0;
        if (Read16(2) != 42 || !Find(Read32(4), 0x8769, exif, count)) {
            return false;
        }
        exif = Read32(exif);
        // When it was taken, or else when it was made digital.
        for (uint16_t tag : {uint16_t{0x9003}, uint16_t{0x9004}}) {
            if (Find(exif, tag, at, count) && count >= 19 &&
                ParseDate(Read32(at), date)) {
                return true;
            }
        }
        return false;
    }

   private:
    bool Has(size_t at, size_t length) const {
        return at <= size_ && length <= size_ - at;
    }
    uint16_t Read16(size_t at) const {
        if (!Has(at, 2)) {
            return 0;
        }
        return static_cast<uint16_t>(little_ ? data_[at] | data_[at + 1] << 8
                                             : data_[at] << 8 | data_[at + 1]);
    }
    uint32_t Read32(size_t at) const {
        if (!Has(at, 4)) {
            return 0;
        }
        uint32_t first = Read16(at);
        uint32_t second = Read16(at + 2);
        return little_ ? first | second << 16 : first << 16 | second;
    }
    // Finds a tag in a directory: `value` is where its value (or the place of
    // its value) is.
    bool Find(uint32_t directory, uint16_t tag, uint32_t& value,
              uint32_t& count) const {
        if (!directory || !Has(directory, 2)) {
            return false;
        }
        uint32_t entries = Read16(directory);
        for (uint32_t i = 0; i < entries; i++) {
            size_t at = static_cast<size_t>(directory) + 2 + i * 12;
            if (!Has(at, 12)) {
                return false;
            }
            if (Read16(at) == tag) {
                count = Read32(at + 4);
                value = static_cast<uint32_t>(at + 8);
                return true;
            }
        }
        return false;
    }
    // "2026:12:17 21:57:27"
    bool ParseDate(uint32_t at, Date& date) const {
        if (!Has(at, 19)) {
            return false;
        }
        auto number = [&](size_t from, int digits) {
            int result = 0;
            for (int i = 0; i < digits; i++) {
                uint8_t c = data_[at + from + i];
                if (c < '0' || c > '9') {
                    return -1;
                }
                result = result * 10 + (c - '0');
            }
            return result;
        };
        Date found = {number(0, 4),  number(5, 2),  number(8, 2),
                      number(11, 2), number(14, 2), number(17, 2)};
        if (!IsValid(found)) {
            return false;
        }
        date = found;
        return true;
    }

    const uint8_t* data_;
    size_t size_;
    bool little_ = false;
};

// `data` is the start of a JPEG file.
inline bool JpegDateTaken(const uint8_t* data, size_t size, Date& date) {
    if (size < 4 || data[0] != 0xFF || data[1] != 0xD8) {
        return false;
    }
    size_t at = 2;
    while (at + 4 <= size && data[at] == 0xFF) {
        uint8_t marker = data[at + 1];
        if (marker == 0xFF) {  // Padding
            at++;
            continue;
        }
        if (marker == 0xDA || marker == 0xD9) {
            return false;  // The picture itself
        }
        size_t length = static_cast<size_t>(data[at + 2]) << 8 | data[at + 3];
        if (length < 2) {
            return false;
        }
        size_t start = at + 4;
        size_t end = at + 2 + length;
        size_t have = end < size ? end : size;
        static const uint8_t kExif[] = {'E', 'x', 'i', 'f', 0, 0};
        if (marker == 0xE1 && start + sizeof(kExif) <= have) {
            bool exif = true;
            for (size_t i = 0; i < sizeof(kExif); i++) {
                exif = exif && data[start + i] == kExif[i];
            }
            if (exif &&
                ExifReader(data + start + sizeof(kExif),
                           have - start - sizeof(kExif))
                    .DateTaken(date)) {
                return true;
            }
        }
        at = end;
    }
    return false;
}

////////////////////////////////////////////////////////////////////////////////
// Dates in file names: PXL_20261218_025727899.jpg, IMG_20261217_215727.jpg,
// IMG-20261217-WA0003.jpg, Screenshot 2026-12-17 215727.png,
// 2026-12-17 21.57.27.jpg, FB_IMG_1766012345678.jpg.

// Days since 1970, and back.
inline int64_t DaysFromDate(int year, int month, int day) {
    year -= month <= 2;
    int64_t era = (year >= 0 ? year : year - 399) / 400;
    int64_t yearOfEra = year - era * 400;
    int64_t dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    int64_t dayOfEra =
        yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
    return era * 146097 + dayOfEra - 719468;
}

inline Date DateFromSeconds(int64_t seconds) {
    int64_t days = seconds / 86400;
    int64_t rest = seconds % 86400;
    if (rest < 0) {
        rest += 86400;
        days--;
    }
    days += 719468;
    int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    int64_t dayOfEra = days - era * 146097;
    int64_t yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 -
                         dayOfEra / 146096) /
                        365;
    int64_t dayOfYear =
        dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
    int64_t shifted = (5 * dayOfYear + 2) / 153;
    Date date;
    date.day = static_cast<int>(dayOfYear - (153 * shifted + 2) / 5 + 1);
    date.month = static_cast<int>(shifted < 10 ? shifted + 3 : shifted - 9);
    date.year = static_cast<int>(yearOfEra + era * 400 + (date.month <= 2));
    date.hour = static_cast<int>(rest / 3600);
    date.minute = static_cast<int>(rest / 60 % 60);
    date.second = static_cast<int>(rest % 60);
    return date;
}

inline bool IsDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }

// Reads `digits` digits at `at` and moves past them. -1 if they aren't there.
inline int TakeNumber(const std::wstring& text, size_t& at, int digits) {
    int result = 0;
    for (int i = 0; i < digits; i++) {
        if (at + i >= text.size() || !IsDigit(text[at + i])) {
            return -1;
        }
        result = result * 10 + (text[at + i] - L'0');
    }
    at += digits;
    return result;
}

// Finds a date in a file name. `utc` is set if it's in universal time rather
// than the time where the picture was taken. `latestYear` keeps long numbers
// that aren't dates out: pictures aren't from the future.
inline bool NameDate(const std::wstring& name, int latestYear, Date& date,
                     bool& utc) {
    auto startsWith = [&](const wchar_t* prefix) {
        size_t i = 0;
        for (; prefix[i]; i++) {
            if (i >= name.size() ||
                std::towlower(name[i]) != std::towlower(prefix[i])) {
                return false;
            }
        }
        return true;
    };
    utc = false;

    // Milliseconds since 1970.
    if (startsWith(L"FB_IMG_") || startsWith(L"received_")) {
        size_t at = name.find(L'_', name[0] == L'F' || name[0] == L'f' ? 3 : 0) +
                    1;
        size_t end = at;
        int64_t value = 0;
        while (end < name.size() && IsDigit(name[end]) && end - at < 14) {
            value = value * 10 + (name[end++] - L'0');
        }
        if (end - at == 13) {
            Date found = DateFromSeconds(value / 1000);
            if (found.year >= 1995 && found.year <= latestYear) {
                date = found;
                utc = true;
                return true;
            }
        }
        return false;
    }

    for (size_t start = 0; start + 8 <= name.size(); start++) {
        if (!IsDigit(name[start]) || (start && IsDigit(name[start - 1]))) {
            continue;
        }
        size_t at = start;
        Date found;
        found.year = TakeNumber(name, at, 4);
        wchar_t separator = 0;
        if (at < name.size() && (name[at] == L'-' || name[at] == L'_' ||
                                 name[at] == L'.')) {
            separator = name[at++];
        }
        found.month = TakeNumber(name, at, 2);
        if (separator) {
            if (at >= name.size() || name[at] != separator) {
                continue;
            }
            at++;
        }
        found.day = TakeNumber(name, at, 2);
        if (found.year < 1990 || found.year > latestYear || !IsValid(found)) {
            continue;
        }

        // The time, if it follows.
        size_t timeAt = at;
        bool gap = false;
        if (timeAt + 4 <= name.size() && name.compare(timeAt, 4, L" at ") == 0) {
            timeAt += 4;
            gap = true;
        } else if (timeAt < name.size() &&
                   (name[timeAt] == L'_' || name[timeAt] == L'-' ||
                    name[timeAt] == L' ' || name[timeAt] == L'T')) {
            timeAt++;
            gap = true;
        }
        Date withTime = found;
        bool timed = false;
        withTime.hour = TakeNumber(name, timeAt, 2);
        auto skipSeparator = [&] {
            if (timeAt < name.size() &&
                (name[timeAt] == L'.' || name[timeAt] == L'-' ||
                 name[timeAt] == L'_' || name[timeAt] == L':')) {
                timeAt++;
            }
        };
        if (withTime.hour >= 0) {
            skipSeparator();
            withTime.minute = TakeNumber(name, timeAt, 2);
            skipSeparator();
            withTime.second = TakeNumber(name, timeAt, 2);
            timed = withTime.minute >= 0 && withTime.second >= 0 &&
                    IsValid(withTime);
        }
        // More digits right after a compact date: a time, or not a date.
        if (!gap && at < name.size() && IsDigit(name[at]) && !timed) {
            continue;
        }
        date = timed ? withTime : found;
        // Google's phones name pictures in universal time.
        utc = timed && startsWith(L"PXL_");
        return true;
    }
    return false;
}

////////////////////////////////////////////////////////////////////////////////
// Folders

enum class Layout {
    YearMonth,        // 2026\December
    YearNumberMonth,  // 2026\12 December
    Month,            // 2026-12
    Day,              // 2026\2026-12-17
    Year,             // 2026
    Count,
};

inline std::wstring Digits(int value, size_t width) {
    std::wstring text = std::to_wstring(value);
    return text.size() < width ? std::wstring(width - text.size(), L'0') + text
                               : text;
}

inline std::wstring FolderFor(const Date& date, Layout layout,
                              const std::wstring& monthName) {
    std::wstring year = Digits(date.year, 4);
    std::wstring month = Digits(date.month, 2);
    switch (layout) {
        case Layout::YearNumberMonth:
            return year + L"\\" + month + L" " + monthName;
        case Layout::Month:
            return year + L"-" + month;
        case Layout::Day:
            return year + L"\\" + year + L"-" + month + L"-" +
                   Digits(date.day, 2);
        case Layout::Year:
            return year;
        default:
            return year + L"\\" + monthName;
    }
}

////////////////////////////////////////////////////////////////////////////////
// Kinds of files

enum class Kind { Other, Picture, Video };

// `extension` is lowercase, with its dot.
inline Kind KindOf(const std::wstring& extension) {
    for (const wchar_t* picture :
         {L".jpg", L".jpeg", L".jpe", L".jfif", L".png", L".heic", L".heif",
          L".avif", L".webp", L".gif", L".bmp", L".tif", L".tiff", L".dng",
          L".cr2", L".cr3", L".nef", L".arw", L".orf", L".rw2", L".raf"}) {
        if (extension == picture) {
            return Kind::Picture;
        }
    }
    for (const wchar_t* video :
         {L".mp4", L".m4v", L".mov", L".3gp", L".mkv", L".avi", L".webm",
          L".wmv", L".mts", L".m2ts", L".mpg", L".mpeg"}) {
        if (extension == video) {
            return Kind::Video;
        }
    }
    return Kind::Other;
}

}  // namespace photodates
