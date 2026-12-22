// Works out how FFmpeg should trim a video or make it smaller, and reads what
// it says about one. Nothing here needs Windows, so it can be tested anywhere;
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

    int Side() const { return std::min(width, height); }  // 1080 for "1080p"
};

enum class Mode {
    Copy,   // The same video, cut without saving it again
    Exact,  // Saved again at the same size
    Side,   // At most so many pixels on the shorter side
    Fit,    // At most so many bytes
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

    static constexpr double kNudge = 0.0005;
    static constexpr double kLargeNudge = 0.14;

    double Seconds() const { return end - start; }
};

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
        if (line.find("Stream #") != std::string::npos) {
            ours = false;
            if (line.find(" Audio: ") != std::string::npos) {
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
                        break;
                    }
                }
            }
        }
        if (ours &&
            (found = line.find("rotation of ")) != std::string::npos) {
            double degrees = std::atof(line.c_str() + found + 12);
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
    double seconds = edit.Seconds();
    if (seconds <= 0) {
        return plan;
    }
    // Some room for what's around the picture and sound
    double rate = static_cast<double>(edit.bytes) * 8 * 0.97 / seconds - 4000;
    if (fileRate > 0) {
        rate = std::min(rate, fileRate);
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
    plan.side = info.Side() > 0 ? std::min(side, info.Side()) : side;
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

// FFmpeg's instructions. Fitting takes two passes (1, then 2) that share
// `log`; other modes take one (0). For Copy, edit.start has to be where the
// cut can start.
inline std::vector<std::wstring> Arguments(const std::wstring& input,
                                           const std::wstring& output,
                                           const Edit& edit, const Info& info,
                                           int pass = 0, const Plan& plan = {},
                                           const std::wstring& log = L"") {
    std::vector<std::wstring> a = {L"-hide_banner", L"-nostdin", L"-y"};
    auto add = [&](std::initializer_list<std::wstring> more) {
        a.insert(a.end(), more);
    };
    double nudge =
        edit.mode == Mode::Copy && edit.start > 0 ? edit.nudge : 0;
    if (edit.start > 0) {
        add({L"-ss", Seconds(edit.start + nudge)});
    }
    add({L"-i", input, L"-t", Seconds(edit.Seconds() - nudge), L"-map",
         L"0:v:0"});
    bool sound = edit.sound && info.sound && pass != 1;
    if (sound) {
        add({L"-map", edit.mode == Mode::Copy ? L"0:a?" : L"0:a:0?"});
    }
    add({L"-map_metadata", L"0", L"-map_chapters", L"-1"});
    if (edit.mode == Mode::Copy) {
        add({L"-c", L"copy"});
    } else {
        bool fit = edit.mode == Mode::Fit;
        int side = fit ? plan.side : edit.mode == Mode::Side ? edit.side : 0;
        add({L"-vf", ScaleFilter(side), L"-c:v", L"libx264", L"-preset",
             L"medium", L"-pix_fmt", L"yuv420p"});
        if (fit) {
            add({L"-b:v", std::to_wstring(plan.videoRate), L"-pass",
                 std::to_wstring(pass), L"-passlogfile", log});
            if (plan.videoRate < 2500000) {
                add({L"-fpsmax", L"30"});
            }
        } else {
            add({L"-crf", edit.mode == Mode::Exact ? L"18" : L"23"});
        }
        if (sound) {
            add({L"-c:a", L"aac", L"-b:a",
                 std::to_wstring(fit ? plan.soundRate : 192000), L"-ac",
                 L"2"});
        }
    }
    if (pass == 1) {
        add({L"-f", L"null", L"-progress", L"pipe:1", L"-nostats", L"-"});
        return a;
    }
    std::wstring extension = Extension(output);
    if (extension == L"mp4" || extension == L"m4v" || extension == L"mov") {
        add({L"-movflags", L"+faststart"});
    }
    add({L"-progress", L"pipe:1", L"-nostats", output});
    return a;
}

}  // namespace trim
