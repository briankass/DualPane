// Works out how FFmpeg should trim, edit or shrink a video, and reads what it
// says about one. Nothing here needs Windows, so it can be tested anywhere;
// running FFmpeg and the window are in main.cpp.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace trim {

struct Info {
    double seconds = 0;  // 0 if the file doesn't say
    int width = 0;       // As it's shown: phones often save videos sideways
    int height = 0;
    bool video = false;
    bool sound = false;
    bool mono = false;    // One channel
    double rate = 0;      // Pictures per second, 0 if not known
    double rotation = 0;  // How it's turned when shown, counterclockwise
    std::string created;  // "2024-05-01T12:30:00.000000Z", if it says

    int Side() const { return std::min(width, height); }  // 1080 for "1080p"
};

enum class Mode {
    Copy,   // The same video, cut without saving it again
    Exact,  // Saved again at the same size
    Side,   // At most so many pixels on the shorter side
    Fit,    // At most so many bytes
};

// Part of a picture, in pixels
struct Box {
    double x = 0;
    double y = 0;
    double width = 0;
    double height = 0;

    bool operator==(const Box&) const = default;
};

// Part of a video, in seconds
struct Range {
    double from = 0;
    double to = 0;

    double Seconds() const { return to - from; }
    bool operator==(const Range&) const = default;
};

// How the picture is turned: mirrored left to right first, if it is, and then
// turned right by so many quarters.
struct Turn {
    int quarters = 0;
    bool mirrored = false;

    bool Any() const { return quarters != 0 || mirrored; }
    bool Sideways() const { return quarters % 2 == 1; }
    void Right() { quarters = (quarters + 1) % 4; }
    // Mirrors what's shown now.
    void Mirror() {
        quarters = (4 - quarters) % 4;
        mirrored = !mirrored;
    }
    bool operator==(const Turn&) const = default;
};

struct Edit {
    double start = 0;
    double end = 0;
    Mode mode = Mode::Copy;
    int side = 0;
    uint64_t bytes = 0;
    bool sound = true;
    // For Copy: how far past `start` to tell FFmpeg to look, so that it finds
    // the frame there and not the one before. Some formats need more.
    double nudge = kNudge;

    static constexpr double kShortest = 0.05;  // Of a piece worth keeping
    static constexpr double kNudge = 0.0005;
    static constexpr double kLargeNudge = 0.14;

    Turn turn;
    bool cropped = false;
    Box crop;  // Of the picture after turning it
    double speed = 1;
    double volume = 1;
    bool fade = false;  // The sound, in and out

    std::vector<Range> cuts;  // Left out between start and end

    // What's kept, in order
    std::vector<Range> Pieces() const {
        std::vector<Range> sorted = cuts;
        std::sort(sorted.begin(), sorted.end(),
                  [](const Range& a, const Range& b) { return a.from < b.from; });
        std::vector<Range> pieces;
        double at = start;
        for (const Range& cut : sorted) {
            double from = std::min(cut.from, end);
            if (from - at >= kShortest) {
                pieces.push_back({at, from});
            }
            at = std::max(at, cut.to);
        }
        if (end - at >= kShortest) {
            pieces.push_back({at, end});
        }
        return pieces;
    }
    double Seconds() const {
        double seconds = 0;
        for (const Range& piece : Pieces()) {
            seconds += piece.Seconds();
        }
        return seconds;
    }
    double SavedSeconds() const { return Seconds() / speed; }
    bool operator==(const Edit&) const = default;
    // Whether the pictures or their times change
    bool ChangesPicture() const {
        return turn.Any() || cropped || speed != 1;
    }
    bool ChangesSound() const {
        return speed != 1 || volume != 1 || fade;
    }
};

// The cuts with this one added: in order, and as one where they meet.
inline std::vector<Range> AddCut(std::vector<Range> cuts, Range cut) {
    if (cut.from > cut.to) {
        std::swap(cut.from, cut.to);
    }
    cuts.push_back(cut);
    std::sort(cuts.begin(), cuts.end(),
              [](const Range& a, const Range& b) { return a.from < b.from; });
    std::vector<Range> result;
    for (const Range& one : cuts) {
        if (!result.empty() &&
            one.from <= result.back().to + Edit::kShortest) {
            result.back().to = std::max(result.back().to, one.to);
        } else {
            result.push_back(one);
        }
    }
    return result;
}

// The same with only the cuts that have something on both sides.
inline Edit Simpler(Edit edit) {
    std::vector<Range> pieces = edit.Pieces();
    edit.cuts.clear();
    if (!pieces.empty()) {
        edit.start = pieces.front().from;
        edit.end = pieces.back().to;
    }
    for (size_t i = 1; i < pieces.size(); i++) {
        edit.cuts.push_back({pieces[i - 1].to, pieces[i].from});
    }
    return edit;
}

// Where quick cuts go, given where each piece can start: `keys` has one for
// each piece. Empty if a cut would disappear.
inline std::vector<Range> QuickPieces(const Edit& edit,
                                      const std::vector<double>& keys) {
    std::vector<Range> pieces = edit.Pieces();
    for (size_t i = 0; i < pieces.size(); i++) {
        if (i >= keys.size() || keys[i] < 0 ||
            (i > 0 && keys[i] < pieces[i - 1].to + Edit::kShortest)) {
            return {};
        }
        pieces[i].from = keys[i];
    }
    return pieces;
}

struct Size {
    int width = 0;
    int height = 0;

    int Side() const { return std::min(width, height); }
};

// The whole picture after turning it
inline Size TurnedSize(const Info& info, const Turn& turn) {
    return turn.Sideways() ? Size{info.height, info.width}
                           : Size{info.width, info.height};
}

inline int Even(double value) {
    return static_cast<int>(value / 2 + 0.5) * 2;
}

// The crop as the encoder needs it: in even pixels, and inside the picture.
inline Box CropPixels(const Info& info, const Edit& edit) {
    Size whole = TurnedSize(info, edit.turn);
    Box box;
    box.width = std::clamp(Even(edit.crop.width), 16,
                           std::max(16, whole.width / 2 * 2));
    box.height = std::clamp(Even(edit.crop.height), 16,
                            std::max(16, whole.height / 2 * 2));
    box.x = std::clamp(Even(edit.crop.x), 0,
                       std::max(0, whole.width - static_cast<int>(box.width)));
    box.y = std::clamp(Even(edit.crop.y), 0,
                       std::max(0, whole.height - static_cast<int>(box.height)));
    return box;
}

// How large the saved picture is, before making it smaller
inline Size EditedSize(const Info& info, const Edit& edit) {
    if (edit.cropped) {
        Box box = CropPixels(info, edit);
        return {static_cast<int>(box.width), static_cast<int>(box.height)};
    }
    return TurnedSize(info, edit.turn);
}

// The largest box of this shape (width / height), in the middle.
inline Box FitShape(double shape, const Size& picture) {
    Box box;
    box.width = std::min<double>(picture.width, picture.height * shape);
    box.height = std::min<double>(picture.height, box.width / shape);
    box.width = box.height * shape;
    box.x = (picture.width - box.width) / 2;
    box.y = (picture.height - box.height) / 2;
    return box;
}

// What part of a crop box is being dragged. Corners are two sides.
enum Side : int { kLeft = 1, kTop = 2, kRight = 4, kBottom = 8, kAll = 16 };

// The box after dragging part of it by dx, dy. `shape` is what it has to keep,
// or 0. It stays in the picture and doesn't get smaller than `least`.
inline Box DragBox(const Box& box, int part, double dx, double dy, double shape,
                   const Size& picture, double least) {
    Box result = box;
    if (part == kAll) {
        result.x = std::clamp(box.x + dx, 0.0,
                              std::max(0.0, picture.width - box.width));
        result.y = std::clamp(box.y + dy, 0.0,
                              std::max(0.0, picture.height - box.height));
        return result;
    }
    double right = box.x + box.width;
    double bottom = box.y + box.height;
    // As far as it can go from the side that stays
    double widest = part & kLeft ? right : picture.width - box.x;
    double tallest = part & kTop ? bottom : picture.height - box.y;
    double width = part & kLeft    ? box.width - dx
                   : part & kRight ? box.width + dx
                                   : box.width;
    double height = part & kTop      ? box.height - dy
                    : part & kBottom ? box.height + dy
                                     : box.height;
    if (shape > 0) {
        bool wide = part & (kLeft | kRight);
        bool tall = part & (kTop | kBottom);
        width = wide && tall ? std::max(width, height * shape)
                : tall       ? height * shape
                             : width;
        widest = std::min(widest, tallest * shape);
        double smallest = std::max(least, least * shape);
        width = std::clamp(width, std::min(smallest, widest), widest);
        height = width / shape;
    } else {
        width = std::clamp(width, std::min(least, widest), widest);
        height = std::clamp(height, std::min(least, tallest), tallest);
    }
    result.width = width;
    result.height = height;
    if (part & kLeft) {
        result.x = right - width;
    }
    if (part & kTop) {
        result.y = bottom - height;
    }
    return result;
}

// Where a box is after turning the picture (of this size) right.
inline Box TurnBox(const Box& box, const Size& picture) {
    return {picture.height - box.y - box.height, box.x, box.height, box.width};
}

inline Box MirrorBox(const Box& box, const Size& picture) {
    return {picture.width - box.x - box.width, box.y, box.width, box.height};
}

// "0:03.2" or "1:02:03.4"
inline std::wstring ClockText(double seconds) {
    long long tenths = std::llround(std::max(0.0, seconds) * 10);
    wchar_t text[48];
    long long whole = tenths / 10;
    if (whole >= 3600) {
        std::swprintf(text, 48, L"%lld:%02lld:%02lld.%lld", whole / 3600,
                      whole / 60 % 60, whole % 60, tenths % 10);
    } else {
        std::swprintf(text, 48, L"%lld:%02lld.%lld", whole / 60, whole % 60,
                      tenths % 10);
    }
    return text;
}

// "00:01:02.50" in seconds, or 0.
inline double ReadClock(const std::string& text) {
    int hours = 0, minutes = 0, seconds = 0, hundredths = 0;
    if (std::sscanf(text.c_str(), "%d:%d:%d.%2d", &hours, &minutes, &seconds,
                    &hundredths) != 4) {
        return 0;
    }
    return hours * 3600.0 + minutes * 60.0 + seconds + hundredths / 100.0;
}

// From what "ffmpeg -i" says.
inline Info ReadInfo(const std::string& text) {
    Info info;
    bool turned = false;
    bool ours = false;  // In the lines about the video that is used
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) {
            end = text.size();
        }
        std::string line = text.substr(at, end - at);
        at = end + 1;
        size_t found;
        if (info.seconds == 0 &&
            (found = line.find("Duration: ")) != std::string::npos) {
            info.seconds = ReadClock(line.substr(found + 10));
        }
        if (info.created.empty() &&
            line.find(" creation_time ") != std::string::npos &&
            (found = line.find(": ")) != std::string::npos) {
            info.created = line.substr(found + 2);
        }
        if (line.find("Stream #") != std::string::npos) {
            ours = false;
            if (line.find(" Audio: ") != std::string::npos) {
                if (!info.sound) {
                    info.mono = line.find(", mono") != std::string::npos;
                }
                info.sound = true;
            } else if ((found = line.find(" Video: ")) != std::string::npos &&
                       !info.video &&
                       line.find("(attached pic)") == std::string::npos) {
                // "..., yuv420p(tv, bt709), 1920x1080 [SAR 1:1 DAR 16:9], ..."
                while ((found = line.find(", ", found)) != std::string::npos) {
                    found += 2;
                    int width = 0, height = 0, length = 0;
                    if (std::sscanf(line.c_str() + found, "%dx%d%n", &width,
                                    &height, &length) == 2 &&
                        width > 0 && height > 0) {
                        info.width = width;
                        info.height = height;
                        info.video = ours = true;
                        size_t fps = line.find(" fps", found);
                        if (fps != std::string::npos) {
                            size_t before = line.rfind(' ', fps - 1);
                            info.rate = std::atof(line.c_str() + before);
                        }
                        break;
                    }
                }
            }
        }
        if (ours &&
            (found = line.find("rotation of ")) != std::string::npos) {
            double degrees = std::atof(line.c_str() + found + 12);
            info.rotation = degrees;
            turned = std::lround(std::fabs(degrees) / 90) % 2 == 1;
        }
    }
    if (turned) {
        std::swap(info.width, info.height);
    }
    return info;
}

// Where a cut without saving again would start, from the packet FFmpeg lists
// for `start` ("0, dts, pts, duration, ..."), or -1.
inline double ReadKeyTime(const std::string& text, double start) {
    int one = 0, base = 0;
    size_t at = text.find("#tb 0: ");
    if (at == std::string::npos ||
        std::sscanf(text.c_str() + at, "#tb 0: %d/%d", &one, &base) != 2 ||
        base <= 0) {
        return -1;
    }
    size_t line = text.find("\n0,", at);
    long long dts = 0, pts = 0;
    if (line == std::string::npos ||
        std::sscanf(text.c_str() + line, "\n0, %lld, %lld", &dts, &pts) != 2) {
        return -1;
    }
    return std::max(0.0, start + static_cast<double>(pts) * one / base);
}

inline std::wstring Seconds(double seconds) {
    wchar_t text[48];
    std::swprintf(text, 48, L"%.4f", std::max(0.0, seconds));
    // Some languages write a comma, which FFmpeg doesn't read.
    std::wstring result = text;
    std::replace(result.begin(), result.end(), L',', L'.');
    return result;
}

// Asks FFmpeg which packet a cut at `start` would begin with.
inline std::vector<std::wstring> KeyArguments(const std::wstring& input,
                                              double start) {
    std::vector<std::wstring> a = {L"-hide_banner", L"-nostdin", L"-v",
                                   L"error"};
    if (start > 0) {
        a.insert(a.end(), {L"-ss", Seconds(start)});
    }
    a.insert(a.end(), {L"-i", input, L"-map", L"0:v:0", L"-c", L"copy",
                       L"-frames:v", L"1", L"-f", L"framecrc", L"-"});
    return a;
}

inline std::wstring Extension(const std::wstring& path) {
    size_t dot = path.find_last_of(L'.');
    std::wstring result =
        dot == std::wstring::npos ? L"" : path.substr(dot + 1);
    for (wchar_t& c : result) {
        c = c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c;
    }
    return result;
}

// The kinds of files that can be cut without saving them again.
inline bool CanCopy(const std::wstring& path) {
    std::wstring extension = Extension(path);
    for (const wchar_t* known :
         {L"mp4", L"m4v", L"mov", L"3gp", L"mkv", L"webm"}) {
        if (extension == known) {
            return true;
        }
    }
    return false;
}

// Whether this can be done without saving the pictures again. Turning can in
// some kinds of files: they say how to show the pictures.
inline bool CanCopy(const std::wstring& path, const Edit& edit) {
    if (!CanCopy(path) || edit.cropped || edit.speed != 1 ||
        edit.turn.mirrored || (!edit.cuts.empty() && edit.ChangesSound())) {
        return false;
    }
    std::wstring extension = Extension(path);
    return edit.turn.quarters == 0 ||
           (extension != L"mkv" && extension != L"webm");
}

inline std::wstring NewExtension(const std::wstring& path, Mode mode) {
    return mode == Mode::Copy ? Extension(path) : L"mp4";
}

// How to make a video fit in a number of bytes.
struct Plan {
    bool possible = false;
    int videoRate = 0;  // Bits per second
    int soundRate = 0;
    int side = 0;  // Pixels on the shorter side
};

// `fileRate` is the original's, so that it never grows. `smaller` is for
// another try when the first turned out too large: 0.9 aims 10% lower.
inline Plan PlanFit(const Edit& edit, const Info& info, double fileRate,
                    double smaller = 1) {
    Plan plan;
    double seconds = edit.SavedSeconds();
    if (seconds <= 0) {
        return plan;
    }
    // Some room for what's around the picture and sound
    double rate = static_cast<double>(edit.bytes) * 8 * 0.97 / seconds - 4000;
    if (fileRate > 0) {
        // Playing it faster needs more for each second.
        rate = std::min(rate, fileRate * std::max(1.0, edit.speed));
    }
    rate = std::min(rate * smaller, 40e6);
    if (edit.sound && info.sound) {
        plan.soundRate = rate > 1200000  ? 128000
                         : rate > 500000 ? 96000
                         : rate > 250000 ? 64000
                                         : 32000;
    }
    plan.videoRate = static_cast<int>(rate - plan.soundRate);
    plan.possible = plan.videoRate >= 100000;  // Less is a smudge
    int side = plan.videoRate > 12000000  ? 2160
               : plan.videoRate > 3500000 ? 1080
               : plan.videoRate > 1400000 ? 720
               : plan.videoRate > 500000  ? 480
               : plan.videoRate > 220000  ? 360
                                          : 240;
    int whole = EditedSize(info, edit).Side();
    plan.side = whole > 0 ? std::min(side, whole) : side;
    return plan;
}

// The shorter side at most this long, and both even, which the encoder needs.
inline std::wstring ScaleFilter(int side) {
    if (side <= 0) {
        return L"scale=trunc(iw/2)*2:trunc(ih/2)*2";
    }
    std::wstring s = std::to_wstring(side);
    return L"scale='if(gt(iw,ih),-2,trunc(min(" + s +
           L",iw)/2)*2)':'if(gt(iw,ih),trunc(min(" + s + L",ih)/2)*2,-2)'";
}

// The picture's changes, in the order they were made, ending in the size.
inline std::wstring PictureFilter(const Edit& edit, const Info& info,
                                  int side) {
    std::wstring filter;
    if (!edit.cuts.empty()) {
        // FFmpeg starts at the first piece, so times count from there.
        std::vector<Range> pieces = edit.Pieces();
        std::wstring keep, earlier;
        for (size_t i = 0; i < pieces.size(); i++) {
            std::wstring from = Seconds(pieces[i].from - pieces[0].from);
            std::wstring to = Seconds(pieces[i].to - pieces[0].from);
            keep += (i ? L"+gte(t," + from + L")" : std::wstring()) +
                    (i ? L"*" : L"") + L"lt(t," + to + L")";
            if (i) {
                earlier += L"-if(gte(T," + from + L")," +
                           Seconds(pieces[i].from - pieces[i - 1].to) +
                           L"/TB,0)";
            }
        }
        filter += L"select='" + keep + L"',setpts='PTS" + earlier + L"',";
    }
    if (edit.turn.mirrored) {
        filter += L"hflip,";
    }
    static const wchar_t* const kTurns[] = {L"", L"transpose=clock,",
                                            L"hflip,vflip,",
                                            L"transpose=cclock,"};
    filter += kTurns[edit.turn.quarters % 4];
    if (edit.cropped) {
        Box box = CropPixels(info, edit);
        for (double value : {box.width, box.height, box.x, box.y}) {
            filter += (filter.empty() || filter.back() == L',' ? L"crop="
                                                               : L":") +
                      std::to_wstring(static_cast<int>(value));
        }
        filter += L",";
    }
    if (edit.speed != 1) {
        filter += L"setpts=PTS/" + Seconds(edit.speed) + L",";
        if (edit.speed > 1) {
            // Otherwise it would get that many more pictures a second.
            double rate = info.rate > 0 ? std::min(info.rate, 60.0) : 30;
            filter += L"fps=" + Seconds(rate) + L",";
        }
    }
    return filter + ScaleFilter(side);
}

// The sound's changes, or empty.
inline std::wstring SoundFilter(const Edit& edit) {
    std::wstring filter;
    auto add = [&](const std::wstring& more) {
        filter += (filter.empty() ? L"" : L",") + more;
    };
    if (!edit.cuts.empty()) {
        // Each piece fades for a moment, so that there are no clicks between.
        std::vector<Range> pieces = edit.Pieces();
        std::wstring count = std::to_wstring(pieces.size());
        std::wstring graph = L"aresample=async=1:first_pts=0,asplit=" + count;
        std::wstring parts, names;
        for (size_t i = 0; i < pieces.size(); i++) {
            std::wstring n = std::to_wstring(i);
            std::wstring length = Seconds(pieces[i].Seconds());
            graph += L"[p" + n + L"]";
            parts += L";[p" + n + L"]atrim=start=" +
                     Seconds(pieces[i].from - pieces[0].from) + L":end=" +
                     Seconds(pieces[i].to - pieces[0].from) +
                     L",asetpts=PTS-STARTPTS";
            if (i > 0) {
                parts += L",afade=t=in:d=0.01";
            }
            if (i + 1 < pieces.size()) {
                parts += L",afade=t=out:st=" +
                         Seconds(pieces[i].Seconds() - 0.01) + L":d=0.01";
            }
            parts += L",apad=whole_dur=" + length + L"[q" + n + L"]";
            names += L"[q" + n + L"]";
        }
        add(graph + parts + L";" + names + L"concat=n=" + count +
            L":v=0:a=1");
    }
    if (edit.speed != 1) {
        double speed = edit.speed;
        for (; speed < 0.5; speed *= 2) {
            add(L"atempo=0.5");
        }
        add(L"atempo=" + Seconds(speed));
    }
    if (edit.volume != 1) {
        add(L"volume=" + Seconds(edit.volume));
        if (edit.volume > 1) {
            add(L"alimiter=limit=0.95:level=false");  // No crackling
        }
    }
    if (edit.fade) {
        double seconds = edit.SavedSeconds();
        double fade = std::min(1.0, seconds / 4);
        add(L"afade=t=in:d=" + Seconds(fade));
        add(L"afade=t=out:st=" + Seconds(seconds - fade) + L":d=" +
            Seconds(fade));
    }
    return filter;
}

// FFmpeg's instructions. Fitting takes two passes (1, then 2) that share
// `log`; other modes take one (0). For Copy, edit.start has to be where the
// cut can start.
inline std::vector<std::wstring> Arguments(const std::wstring& input,
                                           const std::wstring& output,
                                           const Edit& whole, const Info& info,
                                           int pass = 0, const Plan& plan = {},
                                           const std::wstring& log = L"") {
    const Edit edit = Simpler(whole);
    std::vector<std::wstring> a = {L"-hide_banner", L"-nostdin", L"-y"};
    auto add = [&](std::initializer_list<std::wstring> more) {
        a.insert(a.end(), more);
    };
    double nudge =
        edit.mode == Mode::Copy && edit.start > 0 ? edit.nudge : 0;
    if (edit.start > 0) {
        add({L"-ss", Seconds(edit.start + nudge)});
    }
    bool copy = edit.mode == Mode::Copy;
    if (copy && edit.turn.quarters) {
        // Instead of how it's turned now
        add({L"-display_rotation:v:0",
             Seconds(std::fmod(info.rotation + 720 - 90 * edit.turn.quarters,
                               360))});
    }
    add({L"-i", input, L"-t", Seconds(edit.SavedSeconds() - nudge), L"-map",
         L"0:v:0"});
    bool sound = edit.sound && info.sound && pass != 1;
    if (sound) {
        add({L"-map",
             copy && !edit.ChangesSound() ? L"0:a?" : L"0:a:0?"});
    }
    add({L"-map_metadata", L"0", L"-map_chapters", L"-1"});
    std::wstring extension = Extension(output);
    bool fit = edit.mode == Mode::Fit;
    if (copy) {
        add({L"-c", L"copy"});
    } else {
        int side = fit ? plan.side : edit.mode == Mode::Side ? edit.side : 0;
        add({L"-vf", PictureFilter(edit, info, side), L"-c:v", L"libx264",
             L"-preset", L"medium", L"-pix_fmt", L"yuv420p"});
        if (fit) {
            add({L"-b:v", std::to_wstring(plan.videoRate), L"-pass",
                 std::to_wstring(pass), L"-passlogfile", log});
            if (plan.videoRate < 2500000) {
                add({L"-fpsmax", L"30"});
            }
        } else {
            add({L"-crf", edit.mode == Mode::Exact ? L"18" : L"23"});
        }
    }
    if (sound && (!copy || edit.ChangesSound())) {
        std::wstring filter = SoundFilter(edit);
        if (!filter.empty()) {
            add({L"-af", filter});
        }
        add({L"-c:a", extension == L"webm" ? L"libopus" : L"aac", L"-b:a",
             std::to_wstring(fit ? plan.soundRate : 192000), L"-ac",
             info.mono ? L"1" : L"2"});
    }
    if (pass == 1) {
        add({L"-f", L"null", L"-progress", L"pipe:1", L"-nostats", L"-"});
        return a;
    }
    if (extension == L"mp4" || extension == L"m4v" || extension == L"mov") {
        add({L"-movflags", L"+faststart"});
    }
    add({L"-progress", L"pipe:1", L"-nostats", output});
    return a;
}

// Saves the picture shown at this time as a JPG, turned and cropped.
inline std::vector<std::wstring> PictureArguments(const std::wstring& input,
                                                  const std::wstring& output,
                                                  const Edit& edit,
                                                  const Info& info, double at) {
    Edit still = edit;
    still.speed = 1;
    still.cuts.clear();
    // FFmpeg gives the first picture from this time on, and the one that's
    // shown started a little earlier.
    at -= 0.9 / (info.rate > 0 ? info.rate : 30);
    // By way of RGB, as JPG has its own kind of colors.
    return {L"-hide_banner", L"-nostdin", L"-y", L"-v", L"error", L"-ss",
            Seconds(at), L"-i", input, L"-map", L"0:v:0", L"-frames:v", L"1",
            L"-vf", PictureFilter(still, info, 0) +
                        L",format=gbrp,scale=out_color_matrix=bt601:"
                        L"out_range=pc,format=yuvj444p",
            L"-map_metadata", L"-1", L"-q:v", L"2", output};
}

}  // namespace trim
