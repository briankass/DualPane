// Reads subtitles (SRT and WebVTT), and finds the ones that belong to a video.
// Nothing here is particular to Windows, so it can be tested anywhere.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <cwctype>
#include <string>
#include <vector>

namespace subtitles {

struct Line {
    double from = 0;
    double to = 0;
    std::wstring text;
};

// "00:01:02,500" or "01:02.500". Moves `at` past it; -1 if it isn't a time.
inline double ReadTime(const std::wstring& text, size_t& at) {
    double seconds = 0;
    double part = 0;
    double scale = 0;
    int parts = 1;
    size_t start = at;
    for (; at < text.size(); at++) {
        wchar_t c = text[at];
        if (c >= L'0' && c <= L'9') {
            if (scale > 0) {
                part += (c - L'0') * scale;
                scale /= 10;
            } else {
                part = part * 10 + (c - L'0');
            }
        } else if (c == L':' && scale == 0) {
            seconds = (seconds + part) * 60;
            part = 0;
            parts++;
        } else if ((c == L',' || c == L'.') && scale == 0) {
            scale = 0.1;
        } else {
            break;
        }
    }
    return at == start || parts < 2 || parts > 3 ? -1 : seconds + part;
}

// Leaves out <i>, {\an8} and the like.
inline std::wstring Plain(const std::wstring& text) {
    std::wstring plain;
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == L'<') {
            wchar_t next = i + 1 < text.size() ? text[i + 1] : 0;
            size_t end = text.find(L'>', i);
            if (end != std::wstring::npos &&
                (std::iswalpha(next) || next == L'/' || std::iswdigit(next))) {
                i = end;
                continue;
            }
        } else if (text[i] == L'{' && i + 1 < text.size() &&
                   text[i + 1] == L'\\') {
            size_t end = text.find(L'}', i);
            if (end != std::wstring::npos) {
                i = end;
                continue;
            }
        } else if (text[i] == L'&') {
            static const std::pair<const wchar_t*, const wchar_t*> kNames[] = {
                {L"&amp;", L"&"},  {L"&lt;", L"<"}, {L"&gt;", L">"},
                {L"&nbsp;", L" "}, {L"&lrm;", L""}, {L"&rlm;", L""}};
            bool found = false;
            for (const auto& [name, value] : kNames) {
                std::wstring whole = name;
                if (text.compare(i, whole.size(), whole) == 0) {
                    plain += value;
                    i += whole.size() - 1;
                    found = true;
                    break;
                }
            }
            if (found) {
                continue;
            }
        }
        plain += text[i];
    }
    return plain;
}

inline std::vector<Line> Read(const std::wstring& text) {
    std::vector<std::wstring> rows(1);
    for (wchar_t c : text) {
        if (c == L'\n') {
            rows.emplace_back();
        } else if (c != L'\r' && c != 0xFEFF) {
            rows.back() += c;
        }
    }
    std::vector<Line> lines;
    for (size_t i = 0; i < rows.size(); i++) {
        size_t arrow = rows[i].find(L"-->");
        if (arrow == std::wstring::npos) {
            continue;
        }
        size_t at = rows[i].find_first_not_of(L" \t");
        Line line;
        line.from = ReadTime(rows[i], at);
        at = rows[i].find_first_not_of(L" \t", arrow + 3);
        line.to = at == std::wstring::npos ? -1 : ReadTime(rows[i], at);
        if (line.from < 0 || line.to <= line.from) {
            continue;
        }
        while (i + 1 < rows.size() &&
               rows[i + 1].find_first_not_of(L" \t") != std::wstring::npos &&
               rows[i + 1].find(L"-->") == std::wstring::npos) {
            line.text += (line.text.empty() ? L"" : L"\n") + rows[++i];
        }
        line.text = Plain(line.text);
        if (line.text.find_first_not_of(L" \t\n") != std::wstring::npos) {
            lines.push_back(std::move(line));
        }
    }
    std::stable_sort(lines.begin(), lines.end(),
                     [](const Line& a, const Line& b) { return a.from < b.from; });
    return lines;
}

// What to show at this time: more than one line if they overlap.
inline std::wstring At(const std::vector<Line>& lines, double time) {
    auto after = std::upper_bound(
        lines.begin(), lines.end(), time,
        [](double value, const Line& line) { return value < line.from; });
    std::wstring shown;
    int looked = 0;
    while (after != lines.begin() && looked++ < 20) {
        --after;
        if (time < after->to) {
            shown = after->text + (shown.empty() ? L"" : L"\n") + shown;
        }
    }
    return shown;
}

// Whether "Trip.en.srt" goes with "Trip.mp4". Without folders.
inline bool BelongsTo(std::wstring name, std::wstring video) {
    auto lower = [](std::wstring& text) {
        for (wchar_t& c : text) {
            c = static_cast<wchar_t>(std::towlower(c));
        }
    };
    lower(name);
    lower(video);
    size_t dot = name.rfind(L'.');
    std::wstring kind = dot == std::wstring::npos ? L"" : name.substr(dot);
    std::wstring base = video.substr(0, video.rfind(L'.'));
    return (kind == L".srt" || kind == L".vtt") &&
           name.compare(0, base.size(), base) == 0 && name[base.size()] == L'.';
}

// The subtitles in a video, from what FFmpeg says about it. Only the ones made
// of text: pictures of text can't be shown.
struct Track {
    int number = 0;  // Among the subtitles
    std::wstring name;
};

inline std::vector<Track> TracksIn(const std::string& about) {
    std::vector<Track> tracks;
    int number = 0;
    size_t at = 0;
    while ((at = about.find("Stream #", at)) != std::string::npos) {
        size_t end = about.find('\n', at);
        std::string row = about.substr(at, end - at);
        at += 8;
        size_t kind = row.find(": Subtitle: ");
        if (kind == std::string::npos) {
            continue;
        }
        std::string codec = row.substr(kind + 12);
        codec = codec.substr(0, codec.find_first_of(" ,(\r"));
        int here = number++;
        if (codec != "subrip" && codec != "ass" && codec != "ssa" &&
            codec != "mov_text" && codec != "webvtt" && codec != "text") {
            continue;
        }
        Track track;
        track.number = here;
        size_t open = row.rfind('(', kind);
        size_t close = open == std::string::npos ? open : row.find(')', open);
        if (close != std::string::npos && close < kind + 1) {
            for (char c : row.substr(open + 1, close - open - 1)) {
                track.name += static_cast<wchar_t>(static_cast<unsigned char>(c));
            }
        }
        tracks.push_back(std::move(track));
    }
    return tracks;
}

}  // namespace subtitles
