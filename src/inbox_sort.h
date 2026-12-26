// Which folder a file from a phone belongs in. Nothing here needs Windows, so
// it can be tested anywhere; moving the files is in main.cpp.
#pragma once

#include <string>

#include "photo_dates.h"

namespace inboxsort {

enum class Group { Photos, Videos, Music, Documents, Other, Count };

// `extension` is lowercase, with its dot.
inline Group GroupOf(const std::wstring& extension) {
    switch (photodates::KindOf(extension)) {
        case photodates::Kind::Picture:
            return Group::Photos;
        case photodates::Kind::Video:
            return Group::Videos;
        default:
            break;
    }
    for (const wchar_t* music :
         {L".mp3", L".m4a", L".aac", L".wav", L".flac", L".ogg", L".oga",
          L".opus", L".wma", L".aif", L".aiff", L".amr", L".mka", L".mid",
          L".midi"}) {
        if (extension == music) {
            return Group::Music;
        }
    }
    for (const wchar_t* document :
         {L".pdf",  L".doc",  L".docx", L".docm", L".dotx", L".rtf",  L".odt",
          L".txt",  L".md",   L".xls",  L".xlsx", L".xlsm", L".xlsb", L".csv",
          L".ods",  L".ppt",  L".pptx", L".pptm", L".ppsx", L".odp",  L".epub",
          L".pages", L".numbers", L".key"}) {
        if (extension == document) {
            return Group::Documents;
        }
    }
    return Group::Other;
}

}  // namespace inboxsort
