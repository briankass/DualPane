// Tests src/video_join.h. Runs anywhere, without FFmpeg.
#include "../src/video_join.h"

using namespace join;
using trim::Mode;

int failures = 0;

void Check(bool ok, const std::string& what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what.c_str());
    failures += !ok;
}

bool Has(const std::vector<std::wstring>& list, const std::wstring& one,
         const std::wstring& next = L"") {
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i] == one &&
            (next.empty() || (i + 1 < list.size() && list[i + 1] == next))) {
            return true;
        }
    }
    return false;
}

Clip Make(const std::wstring& path, int width, int height, double seconds,
          double rate, bool sound = true) {
    Clip clip;
    clip.path = path;
    clip.info.video = true;
    clip.info.width = width;
    clip.info.height = height;
    clip.info.seconds = seconds;
    clip.info.rate = rate;
    clip.info.sound = sound;
    clip.kind = "same";
    clip.bytes = 20000000;
    return clip;
}

int main() {
    std::string one =
        "#format: frame checksums\r\n#software: Lavf61\r\n"
        "#extradata 0, 45, 9680\r\n#dimensions 0: 1280x720\r\n"
        "0, 0, 0, 512, 100, abc\r\n";
    std::string two =
        "#format: frame checksums\n#software: Lavf60\n"
        "#extradata 0, 45, 9680\n#dimensions 0: 1280x720\n"
        "0, 0, 0, 512, 200, def\n";
    Check(!Kind(one).empty() && Kind(one) == Kind(two),
          "saved the same way, with other pictures");
    two.replace(two.find("9680"), 4, "1234");
    Check(Kind(one) != Kind(two), "other settings");
    Check(Kind("").empty() && Kind("#format: frame checksums\n").empty(),
          "nothing to read");

    std::vector<Clip> clips = {Make(L"C:\\a.mp4", 1920, 1080, 10, 29.98),
                               Make(L"C:\\b.MP4", 1920, 1080, 5, 30)};
    Check(CanCopy(clips), "the same kind");
    clips[1].info.rotation = 90;
    Check(!CanCopy(clips), "turned otherwise");
    clips[1].info.rotation = 0;
    clips[1].path = L"C:\\b.mov";
    Check(!CanCopy(clips), "another kind of file");
    clips[1].path = L"C:\\b.mp4";
    clips[0].kind = clips[1].kind = "";
    Check(!CanCopy(clips) && !CanCopy({}), "not known");

    std::vector<Clip> mixed = {Make(L"a.mp4", 1080, 1920, 10, 25),
                               Make(L"b.mp4", 3840, 2160, 5, 59.94, false)};
    trim::Size size = FrameSize(mixed, 0);
    Check(size.width == 2160 && size.height == 3840,
          "the first one's shape, the largest one's size");
    size = FrameSize(mixed, 720);
    Check(size.width == 720 && size.height == 1280, "at most 720p");
    size = FrameSize(clips, 4000);
    Check(size.width == 1920 && size.height == 1080, "never larger");
    Check(ShapesDiffer(mixed) && !ShapesDiffer(clips), "black bars");

    Check(FrameRate(mixed).Text() == L"60000/1001", "59.94");
    Check(FrameRate(mixed, 30).Text() == L"30/1", "at most 30");
    Check(FrameRate(clips).Text() == L"30/1", "30 and nearly 30");
    Check(FrameRate({Make(L"a", 2, 2, 1, 23.98)}).Text() == L"24000/1001",
          "a film");
    Check(FrameRate({Make(L"a", 2, 2, 1, 240)}).Text() == L"60/1", "slow motion");
    Check(FrameRate({Make(L"a", 2, 2, 1, 15)}).Text() == L"15000/1000",
          "a webcam");
    Check(FrameRate({Make(L"a", 2, 2, 1, 0)}).Text() == L"30/1", "no rate");
    Check(std::fabs(PartSeconds(Make(L"a", 2, 2, 1.99, 25), {25, 1}) - 1.96) <
              1e-9,
          "whole pictures");
    Check(PartSeconds(Make(L"a", 2, 2, 0.01, 25), {25, 1}) > 0,
          "at least one picture");

    Plan plan;
    plan.clips = mixed;
    plan.mode = Mode::Exact;
    auto list = PartArguments(plan, 0, L"o.mov");
    Check(Has(list, L"-map", L"0:a:0") && !Has(list, L"lavfi") &&
              Has(list, L"-crf", L"18") && list.back() == L"o.mov",
          "a part with sound");
    list = PartArguments(plan, 1, L"o.mov");
    Check(Has(list, L"-map", L"1:a:0") && Has(list, L"lavfi"),
          "a part without sound gets silence");
    plan.sound = false;
    Check(!Has(PartArguments(plan, 0, L"o.mov"), L"pcm_s16le") &&
              !Has(JoinArguments(plan, L"l", L"o.mp4"), L"0:a:0"),
          "no sound");
    plan.sound = true;
    plan.mode = Mode::Fit;
    plan.bytes = 10000000;
    trim::Plan fit = PlanFit(plan);
    Check(fit.possible && PlanFit(plan, 0.7).videoRate < fit.videoRate,
          "fits in 10 MB");
    list = PartArguments(plan, 0, L"o.mov", 1, fit, L"log");
    Check(list.back() == L"-" && Has(list, L"-pass", L"1") &&
              !Has(list, L"pcm_s16le"),
          "the first pass");

    plan.clips = clips;
    plan.clips[0].info.rotation = -90;
    plan.mode = Mode::Copy;
    list = JoinArguments(plan, L"l.txt", L"o.mp4");
    Check(Has(list, L"-display_rotation:v:0", trim::Seconds(270)) &&
              Has(list, L"-c", L"copy") && !Has(list, L"aac") &&
              Has(list, L"-movflags"),
          "joined as they are");
    Check(!Has(JoinArguments(plan, L"l.txt", L"o.mkv"), L"-movflags"), "mkv");
    Check(ListText({L"C:\\it's.mp4", L"b"}) ==
              L"ffconcat version 1.0\nfile 'C:\\it'\\''s.mp4'\nfile 'b'\n",
          "the list");
    printf("%d failed\n", failures);
    return failures != 0;
}
