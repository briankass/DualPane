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

    // Turning and mirroring: four turns or two mirrors change nothing, and the
    // box stays on the same part.
    Turn turn;
    Size size = {1920, 1080};
    Box box = {100, 200, 300, 400};
    Box moved = box;
    for (int i = 0; i < 4; i++) {
        moved = TurnBox(moved, size);
        std::swap(size.width, size.height);
        turn.Right();
    }
    moved = MirrorBox(MirrorBox(moved, size), size);
    turn.Mirror();
    turn.Mirror();
    Check(!turn.Any() && moved.x == 100 && moved.y == 200 &&
              moved.width == 300 && moved.height == 400,
          "turning around");
    moved = TurnBox({0, 0, 10, 20}, {1920, 1080});
    Check(moved.x == 1060 && moved.y == 0 && moved.width == 20 &&
              moved.height == 10,
          "the top left goes to the top right");
    turn.Right();
    turn.Mirror();
    Check(turn.quarters == 3 && turn.mirrored, "turned, then mirrored");

    box = FitShape(9.0 / 16, {1920, 1080});
    Check(box.width == 607.5 && box.height == 1080 && box.x == 656.25,
          "a tall box in a wide picture");
    bool inside = true;
    for (double shape : {0.0, 1.0, 16.0 / 9, 9.0 / 16}) {
        for (int part : {1, 2, 4, 8, 3, 6, 12, 9, 16}) {
            for (double dx : {-5000.0, -300.0, -7.0, 0.0, 12.0, 5000.0}) {
                for (double dy : {-5000.0, -20.0, 0.0, 400.0, 5000.0}) {
                    Box from = shape > 0 ? FitShape(shape, {800, 600})
                                         : Box{50, 60, 200, 300};
                    Box to = DragBox(from, part, dx, dy, shape, {1920, 1080}, 32);
                    inside = inside && to.x >= -0.001 && to.y >= -0.001 &&
                             to.width >= 31.9 && to.height >= 31.9 &&
                             to.x + to.width <= 1920.001 &&
                             to.y + to.height <= 1080.001 &&
                             (shape == 0 ||
                              std::fabs(to.width / to.height - shape) < 0.001);
                }
            }
        }
    }
    Check(inside, "dragging the box");
    box = DragBox({100, 100, 200, 200}, kLeft | kTop, 50, 20, 0, {1920, 1080},
                  32);
    Check(box.x == 150 && box.y == 120 && box.width == 150 && box.height == 180,
          "dragging a corner");

    Edit art;
    art.end = 10;
    art.mode = Mode::Exact;
    art.turn.Right();
    art.cropped = true;
    art.crop = {11, 21, 501, 301};
    Info wide;
    wide.width = 1920;
    wide.height = 1080;
    wide.rate = 60;
    Check(EditedSize(wide, art).width == 502 &&
              EditedSize(wide, art).height == 302,
          "the size after cropping");
    Check(PictureFilter(art, wide, 0) ==
              L"transpose=clock,crop=502:302:12:22,"
              L"scale=trunc(iw/2)*2:trunc(ih/2)*2",
          "turned and cropped");
    art = {};
    art.end = 8;
    art.speed = 4;
    Check(PictureFilter(art, wide, 0).find(
              L"setpts=PTS/4.0000,fps=60.0000,") == 0 &&
              art.SavedSeconds() == 2 && SoundFilter(art) == L"atempo=4.0000",
          "faster");
    art.speed = 0.25;
    art.volume = 2;
    art.fade = true;
    Check(SoundFilter(art) ==
              L"atempo=0.5,atempo=0.5000,volume=2.0000,"
              L"alimiter=limit=0.95:level=false,afade=t=in:d=1.0000,"
              L"afade=t=out:st=31.0000:d=1.0000",
          "slower, louder and faded");
    art = {};
    Check(SoundFilter(art).empty() && CanCopy(L"a.mkv", art), "no changes");
    art.turn.Right();
    Check(CanCopy(L"a.mp4", art) && !CanCopy(L"a.mkv", art), "turning a copy");
    art.end = 5;
    list = Arguments(L"a.mp4", L"b.mp4", art, phone);
    Check(phone.rotation == -90 && phone.rate == 29.97 &&
              Has(list, L"-display_rotation:v:0", L"180.0000"),
          "turning a phone's video");
    art.turn = {};
    art.volume = 0.5;
    list = Arguments(L"a.webm", L"b.webm", art, phone);
    Check(CanCopy(L"a.webm", art) && Has(list, L"-c", L"copy") &&
              Has(list, L"-c:a", L"libopus") && Has(list, L"-af"),
          "only the sound");
    art.turn.Mirror();
    Check(!CanCopy(L"a.mp4", art), "mirroring");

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
    Edit out;
    out.end = 20;
    out.mode = Mode::Exact;
    out.cuts = AddCut({}, {7, 4});
    Check(out.cuts == std::vector<Range>{{4, 7}}, "dragged to the left");
    Check(out.Seconds() == 17 && out.Pieces().size() == 2, "one cut");
    out.cuts = AddCut(out.cuts, {10, 12});
    Check(out.Seconds() == 15 && out.Pieces().size() == 3, "two cuts");
    Check(AddCut(out.cuts, {6, 11}) == std::vector<Range>{{4, 12}},
          "cuts that meet become one");
    out.start = 1;
    list = Arguments(L"a", L"b.mp4", out, phone);
    Check(Has(list, L"-ss", Seconds(1)) && Has(list, L"-t", Seconds(14)),
          "with the start cut off too");
    Check(PictureFilter(out, phone, 0).find(
              L"select='lt(t," + Seconds(3) + L")+gte(t," + Seconds(6) +
              L")*lt(t," + Seconds(9) + L")+gte(t," + Seconds(11)) == 0 &&
              SoundFilter(out).find(L"concat=n=3") != std::wstring::npos,
          "from both picture and sound");
    out.start = 5;
    Edit simple = Simpler(out);
    Check(simple.start == 7 && simple.cuts.size() == 1, "a cut at the start");
    out.end = 11;
    simple = Simpler(out);
    Check(simple.start == 7 && simple.end == 10 && simple.cuts.empty(),
          "cuts at both ends");
    out.cuts = {{0, 20}};
    Check(out.Seconds() == 0 && out.Pieces().empty(), "nothing left");
    out.start = 0;
    out.end = 20;
    out.cuts = {{4, 7}};
    out.speed = 2;
    Check(out.SavedSeconds() == 8.5, "and faster");
    out.speed = 1;
    Check(CanCopy(L"a.mp4", out), "quickly");
    out.volume = 2;
    Check(!CanCopy(L"a.mp4", out), "not quickly with other sound");
    out.volume = 1;
    Check(QuickPieces(out, {0, 6}) == std::vector<Range>{{0, 4}, {6, 20}},
          "a quick cut goes on a little earlier");
    Check(QuickPieces(out, {0, 4}).empty() && QuickPieces(out, {0}).empty(),
          "a quick cut that isn't possible");
    list = PictureArguments(L"a", L"b.jpg", out, phone, 5);
    Check(Has(list, L"-frames:v", L"1") && list.back() == L"b.jpg" &&
              list[14].find(L"select") == std::wstring::npos,
          "one picture");
    printf("%d failed\n", failures);
    return failures != 0;
}
