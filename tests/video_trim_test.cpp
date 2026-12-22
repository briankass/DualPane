// Tests src/video_trim.h. Runs anywhere, without FFmpeg.
#include "../src/video_trim.h"

using namespace trim;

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

int main() {
    Check(ClockText(0) == L"0:00.0" && ClockText(3.24) == L"0:03.2" &&
              ClockText(59.96) == L"1:00.0" && ClockText(-1) == L"0:00.0" &&
              ClockText(3723.4) == L"1:02:03.4",
          "times");

    Info phone = ReadInfo(
        "Input #0, mov,mp4,m4a,3gp,3g2,mj2, from 'PXL_1.mp4':\r\n"
        "  Duration: 00:01:02.50, start: 0.000000, bitrate: 20788 kb/s\r\n"
        "  Stream #0:0[0x1](eng): Audio: aac (LC) (mp4a / 0x6134706D), 48000 "
        "Hz, stereo, fltp, 192 kb/s (default)\r\n"
        "  Stream #0:1[0x2](eng): Video: hevc (Main 10) (hvc1 / 0x31637668), "
        "yuv420p10le(tv, bt2020nc/bt2020/arib-std-b67), 3840x2160, 20321 kb/s, "
        "29.97 fps, 30 tbr, 90k tbn (default)\r\n"
        "      Side data:\r\n"
        "        displaymatrix: rotation of -90.00 degrees\r\n"
        "  Stream #0:2[0x3](eng): Data: none (mett / 0x7474656D), 0 kb/s\r\n");
    Check(phone.seconds == 62.5 && phone.video && phone.sound &&
              phone.width == 2160 && phone.height == 3840 &&
              phone.Side() == 2160,
          "a phone's video");
    Info screen = ReadInfo(
        "  Duration: N/A, start: 0.000000, bitrate: N/A\n"
        "  Stream #0:0: Video: vp9 (Profile 0), yuv420p(tv), 1920x1080, SAR "
        "1:1 DAR 16:9, 1k tbr, 1k tbn (default)\n");
    Check(screen.seconds == 0 && screen.video && !screen.sound &&
              screen.width == 1920 && screen.height == 1080,
          "a screen recording without its length");
    Info song = ReadInfo(
        "  Duration: 00:03:00.00, start: 0.0, bitrate: 320 kb/s\n"
        "  Stream #0:0: Audio: mp3, 44100 Hz, stereo, fltp, 320 kb/s\n"
        "  Stream #0:1: Video: mjpeg (Baseline), yuvj420p(pc), 600x600 [SAR "
        "1:1 DAR 1:1], 90k tbr, 90k tbn (attached pic)\n");
    Check(!song.video && song.sound, "a song with a cover");
    Check(!ReadInfo("").video && !ReadInfo("Stream #0:0: Video: , x").video,
          "nothing");

    double key = ReadKeyTime(
        "#tb 0: 1/15360\n#media_type 0: video\n#codec_id 0: h264\n"
        "0,     -20992,     -19968,      512,    29395, 0xfb00dc08\n",
        7.3);
    Check(std::fabs(key - 6) < 0.0001, "where a quick cut starts");
    Check(ReadKeyTime("", 3) == -1 && ReadKeyTime("#tb 0: 1/0\n0, 1, 1", 3) == -1,
          "no answer");

    Edit edit;
    edit.start = 6;
    edit.end = 16;
    auto list = Arguments(L"C:\\a b.MOV", L"C:\\out.mov", edit, phone);
    Check(Has(list, L"-ss", L"6.0005") && Has(list, L"-t", L"9.9995") &&
              Has(list, L"-c", L"copy") && Has(list, L"-map", L"0:a?") &&
              Has(list, L"-movflags") && !Has(list, L"-vf") &&
              list.back() == L"C:\\out.mov",
          "a quick cut");
    edit.sound = false;
    Check(!Has(Arguments(L"a.mp4", L"b.mp4", edit, phone), L"-map", L"0:a?"),
          "without sound");
    edit.sound = true;
    edit.mode = Mode::Exact;
    list = Arguments(L"a.mp4", L"b.mp4", edit, phone);
    Check(Has(list, L"-ss", L"6.0000") && Has(list, L"-crf", L"18") &&
              Has(list, L"libx264"),
          "an exact cut");
    edit.start = 0;
    Check(!Has(Arguments(L"a.mp4", L"b.mp4", edit, phone), L"-ss"),
          "from the beginning");

    // Fitting: never more than asked, nor than the original has.
    bool within = true;
    for (uint64_t megabytes : {10, 20, 50, 100}) {
        for (double seconds : {1.0, 10.0, 60.0, 300.0, 1200.0}) {
            Edit fit;
            fit.end = seconds;
            fit.mode = Mode::Fit;
            fit.bytes = megabytes * 1000000;
            Plan plan = PlanFit(fit, phone, 20e6);
            double total = plan.videoRate + plan.soundRate;
            within = within && total * seconds / 8 < fit.bytes &&
                     total <= 20e6 && plan.side <= 2160;
        }
    }
    Check(within, "plans to fit");
    Edit fit;
    fit.mode = Mode::Fit;
    fit.bytes = 10000000;
    fit.end = 60;
    Plan plan = PlanFit(fit, phone, 20e6);
    Check(plan.possible && plan.side == 480 && plan.soundRate == 128000,
          "a minute in 10 MB");
    Check(PlanFit(fit, phone, 20e6, 0.9).videoRate < plan.videoRate,
          "a second try");
    fit.end = 3600;
    Check(!PlanFit(fit, phone, 20e6).possible, "an hour doesn't fit in 10 MB");
    fit.end = 0;
    Check(!PlanFit(fit, phone, 20e6).possible, "nothing to fit");
    fit.end = 5;
    list = Arguments(L"a", L"b.mp4", fit, phone, 1, plan, L"log");
    Check(list.back() == L"-" && !Has(list, L"aac") &&
              Has(list, L"-pass", L"1"),
          "the first pass");

    Check(CanCopy(L"x.MP4") && CanCopy(L"x.webm") && !CanCopy(L"x.avi") &&
              !CanCopy(L"x"),
          "what can be cut quickly");
    Check(NewExtension(L"x.MOV", Mode::Copy) == L"mov" &&
              NewExtension(L"x.webm", Mode::Side) == L"mp4",
          "new names");
    printf("%d failed\n", failures);
    return failures != 0;
}
