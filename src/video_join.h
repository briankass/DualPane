// Works out how FFmpeg should put video clips one after another. Nothing here
// needs Windows, so it can be tested anywhere; running FFmpeg and the window
// are in main.cpp.
//
// Clips that were saved the same way are joined as they are. Others are first
// saved again one by one, all in the same way, and then joined. (Joining them
// in one go would keep every clip open at once, which takes a lot of memory.)
#pragma once

#include "video_trim.h"

namespace join {

struct Clip {
    std::wstring path;
    trim::Info info;
    std::string kind;  // From Kind(): the same if they can be joined as they are
    uint64_t bytes = 0;
};

struct Plan {
    std::vector<Clip> clips;
    trim::Mode mode = trim::Mode::Copy;  // Or Exact, Side or Fit
    int side = 0;
    uint64_t bytes = 0;
    bool sound = true;

    double Seconds() const {
        double seconds = 0;
        for (const Clip& clip : clips) {
            seconds += clip.info.seconds;
        }
        return seconds;
    }
    uint64_t Bytes() const {
        uint64_t total = 0;
        for (const Clip& clip : clips) {
            total += clip.bytes;
        }
        return total;
    }
    bool HasSound() const {
        return std::any_of(clips.begin(), clips.end(),
                           [](const Clip& clip) { return clip.info.sound; });
    }
    bool KeepsSound() const { return sound && HasSound(); }
};

// Asks FFmpeg how a clip was saved.
inline std::vector<std::wstring> KindArguments(const std::wstring& path) {
    return {L"-hide_banner", L"-nostdin", L"-v", L"error", L"-i", path,
            L"-map", L"0:v:0", L"-map", L"0:a:0?", L"-c", L"copy",
            L"-frames:v", L"1", L"-frames:a", L"1", L"-f", L"framehash",
            L"-hash", L"md5", L"-"};
}

// Its answer without the parts about the pictures themselves, or empty.
inline std::string Kind(const std::string& text) {
    std::string kind;
    bool video = false;
    for (size_t at = 0; at < text.size();) {
        size_t end = std::min(text.find('\n', at), text.size());
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (!line.empty() && line[0] == '#' && line.rfind("#software", 0) != 0) {
            kind += line + "\n";
            video = video || line.rfind("#dimensions 0", 0) == 0;
        }
    }
    return video ? kind : "";
}

// Whether they can be joined without saving them again.
inline bool CanCopy(const std::vector<Clip>& clips) {
    if (clips.empty() || !trim::CanCopy(clips[0].path)) {
        return false;
    }
    for (const Clip& clip : clips) {
        if (clip.kind.empty() || clip.kind != clips[0].kind ||
            clip.info.rotation != clips[0].info.rotation ||
            trim::Extension(clip.path) != trim::Extension(clips[0].path)) {
            return false;
        }
    }
    return true;
}

// The first clip decides the shape, and the largest one the size. `side` limits
// the shorter side, unless it's 0.
inline trim::Size FrameSize(const std::vector<Clip>& clips, int side) {
    int largest = 0;
    for (const Clip& clip : clips) {
        largest = std::max(largest, clip.info.Side());
    }
    if (side > 0) {
        largest = std::min(largest, side);
    }
    if (clips.empty() || clips[0].info.Side() <= 0) {
        return {};
    }
    double scale = static_cast<double>(largest) / clips[0].info.Side();
    return {std::max(2, trim::Even(clips[0].info.width * scale)),
            std::max(2, trim::Even(clips[0].info.height * scale))};
}

// Whether some get black bars.
inline bool ShapesDiffer(const std::vector<Clip>& clips) {
    for (const Clip& clip : clips) {
        double first = static_cast<double>(clips[0].info.width) /
                       std::max(1, clips[0].info.height);
        double shape = static_cast<double>(clip.info.width) /
                       std::max(1, clip.info.height);
        if (std::fabs(shape / first - 1) > 0.02) {
            return true;
        }
    }
    return false;
}

// Pictures per second, exactly
struct Rate {
    int pictures = 30;
    int seconds = 1;

    double Value() const { return static_cast<double>(pictures) / seconds; }
    std::wstring Text() const {
        return std::to_wstring(pictures) + L"/" + std::to_wstring(seconds);
    }
};

// The highest of the clips', up to `most`. Phones save 29.98 or so, which
// becomes the usual rate next to it.
inline Rate FrameRate(const std::vector<Clip>& clips, double most = 60) {
    double rate = 0;
    for (const Clip& clip : clips) {
        rate = std::max(rate, clip.info.rate);
    }
    rate = std::min(rate, most);
    if (rate < 1) {
        return {};
    }
    const Rate usual[] = {{24000, 1001}, {24, 1}, {25, 1},       {30000, 1001},
                          {30, 1},       {50, 1}, {60000, 1001}, {60, 1}};
    const Rate* best = nullptr;
    for (const Rate& one : usual) {
        if (std::fabs(one.Value() / rate - 1) < 0.02 &&
            (!best || std::fabs(one.Value() - rate) <
                          std::fabs(best->Value() - rate))) {
            best = &one;
        }
    }
    return best ? *best
                : Rate{static_cast<int>(std::lround(rate * 1000)), 1000};
}

// How long a clip is once it's in whole pictures. Sound gets the same length,
// so that it can't drift away from the picture.
inline double PartSeconds(const Clip& clip, const Rate& rate) {
    double pictures =
        std::max(1.0, std::floor(clip.info.seconds * rate.Value() + 0.01));
    return pictures / rate.Value();
}

inline trim::Plan PlanFit(const Plan& plan, double smaller = 1) {
    trim::Edit edit;
    edit.end = plan.Seconds();
    edit.bytes = plan.bytes;
    edit.sound = plan.sound;
    trim::Info info;
    trim::Size size = FrameSize(plan.clips, 0);
    info.width = size.width;
    info.height = size.height;
    info.sound = plan.HasSound();
    double rate = edit.end > 0
                      ? static_cast<double>(plan.Bytes()) * 8 / edit.end
                      : 0;
    return trim::PlanFit(edit, info, rate, smaller);
}

// Saves one clip in the way they all are before joining them. Fitting takes two
// passes (1, then 2) that share `log`.
inline std::vector<std::wstring> PartArguments(const Plan& plan, size_t index,
                                               const std::wstring& output,
                                               int pass = 0,
                                               const trim::Plan& fit = {},
                                               const std::wstring& log = L"") {
    const Clip& clip = plan.clips[index];
    bool fits = plan.mode == trim::Mode::Fit;
    trim::Size size = FrameSize(plan.clips, fits ? fit.side
                                            : plan.mode == trim::Mode::Side
                                                ? plan.side
                                                : 0);
    Rate rate = FrameRate(plan.clips, fits && fit.videoRate < 2500000 ? 30 : 60);
    std::wstring seconds = trim::Seconds(PartSeconds(clip, rate));
    std::vector<std::wstring> a = {L"-hide_banner", L"-nostdin", L"-y", L"-i",
                                   clip.path};
    auto add = [&](std::initializer_list<std::wstring> more) {
        a.insert(a.end(), more);
    };
    bool sound = plan.KeepsSound() && pass != 1;
    if (sound && !clip.info.sound) {
        add({L"-f", L"lavfi", L"-i", L"anullsrc=r=48000:cl=stereo"});
    }
    add({L"-map", L"0:v:0"});
    if (sound) {
        add({L"-map", clip.info.sound ? L"0:a:0" : L"1:a:0"});
    }
    std::wstring w = std::to_wstring(size.width);
    std::wstring h = std::to_wstring(size.height);
    // The last picture stays if the sound is longer.
    add({L"-vf",
         L"scale=" + w + L":" + h +
             L":force_original_aspect_ratio=decrease:force_divisible_by=2,pad=" +
             w + L":" + h + L":(ow-iw)/2:(oh-ih)/2,setsar=1,fps=" +
             rate.Text() + L":start_time=0,tpad=stop_mode=clone:stop=-1",
         L"-t", seconds, L"-map_metadata", L"-1", L"-map_chapters", L"-1",
         L"-c:v", L"libx264", L"-preset", L"medium", L"-pix_fmt", L"yuv420p",
         L"-x264-params", L"stitchable=1"});
    if (fits) {
        add({L"-b:v", std::to_wstring(fit.videoRate), L"-pass",
             std::to_wstring(pass), L"-passlogfile", log});
    } else {
        add({L"-crf", plan.mode == trim::Mode::Exact ? L"18" : L"23"});
    }
    if (pass == 1) {
        add({L"-f", L"null", L"-progress", L"pipe:1", L"-nostats", L"-"});
        return a;
    }
    if (sound) {
        // Squeezed only once they're joined, so that there's no click between.
        add({L"-af", L"aresample=48000:async=1:first_pts=0,apad", L"-ac", L"2",
             L"-c:a", L"pcm_s16le"});
    }
    add({L"-video_track_timescale", L"90000", L"-progress", L"pipe:1",
         L"-nostats", output});
    return a;
}

// The list of files FFmpeg joins.
inline std::wstring ListText(const std::vector<std::wstring>& paths) {
    std::wstring text = L"ffconcat version 1.0\n";
    for (const std::wstring& path : paths) {
        text += L"file '";
        for (wchar_t c : path) {
            text += c == L'\'' ? std::wstring(L"'\\''") : std::wstring(1, c);
        }
        text += L"'\n";
    }
    return text;
}

// Joins the files in the list: the clips themselves if they're copied, or else
// the parts made of them. The first clip gives the date and such.
inline std::vector<std::wstring> JoinArguments(const Plan& plan,
                                               const std::wstring& list,
                                               const std::wstring& output,
                                               const trim::Plan& fit = {}) {
    std::vector<std::wstring> a = {L"-hide_banner", L"-nostdin", L"-y"};
    auto add = [&](std::initializer_list<std::wstring> more) {
        a.insert(a.end(), more);
    };
    bool copy = plan.mode == trim::Mode::Copy;
    if (copy && plan.clips[0].info.rotation != 0) {
        add({L"-display_rotation:v:0",
             trim::Seconds(std::fmod(plan.clips[0].info.rotation + 360, 360))});
    }
    add({L"-f", L"concat", L"-safe", L"0", L"-i", list, L"-i",
         plan.clips[0].path, L"-map", L"0:v:0"});
    if (plan.KeepsSound()) {
        add({L"-map", L"0:a:0"});
    }
    add({L"-map_metadata", L"1", L"-map_chapters", L"-1", L"-c", L"copy"});
    if (!copy && plan.KeepsSound()) {
        add({L"-c:a", L"aac", L"-b:a",
             std::to_wstring(plan.mode == trim::Mode::Fit ? fit.soundRate
                                                          : 192000)});
    }
    std::wstring extension = trim::Extension(output);
    if (extension == L"mp4" || extension == L"m4v" || extension == L"mov") {
        add({L"-movflags", L"+faststart"});
    }
    add({L"-progress", L"pipe:1", L"-nostats", output});
    return a;
}

}  // namespace join
