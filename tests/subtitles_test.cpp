// Checks reading subtitles and matching them to videos.
#include "../src/subtitles.h"

#include <cmath>
#include <cstdio>

int failed = 0;
void Check(bool ok, const char* what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    failed += !ok;
}

int main() {
    using namespace subtitles;
    auto srt = Read(
        L"\xFEFF" L"1\r\n00:00:01,500 --> 00:00:03,000\r\n<i>Hello</i>\r\nthere"
        L"\r\n\r\n2\r\n01:00:02,000 --> 01:00:04,250\r\n{\\an8}Tom &amp; Ann, 1 < 2\r\n");
    Check(srt.size() == 2, "two lines in an SRT");
    Check(srt[0].text == L"Hello\nthere", "tags left out, rows kept");
    Check(std::fabs(srt[0].from - 1.5) < 1e-6 && std::fabs(srt[0].to - 3) < 1e-6,
          "times");
    Check(std::fabs(srt[1].to - 3604.25) < 1e-6, "hours");
    Check(srt[1].text == L"Tom & Ann, 1 < 2", "a real < stays");
    auto vtt = Read(
        L"WEBVTT\n\nNOTE a --> b\n\n00:01.000 --> 00:02.000 align:start\nOne\n\n"
        L"00:01.500 --> 00:05.000\nTwo\n00:06.000 --> 00:05.000\nWrong\n");
    Check(vtt.size() == 2, "WebVTT, without what isn't right");
    Check(At(vtt, 0.5).empty(), "nothing before the first");
    Check(At(vtt, 1.2) == L"One", "one at a time");
    Check(At(vtt, 1.7) == L"One\nTwo", "two that overlap");
    Check(At(vtt, 3) == L"Two", "the longer one stays");
    Check(At(vtt, 9).empty(), "nothing after the last");
    Check(Read(L"").empty() && Read(L"-->").empty(), "nothing to read");
    Check(BelongsTo(L"Trip.srt", L"trip.MP4"), "same name");
    Check(BelongsTo(L"Trip.en.vtt", L"Trip.mp4"), "with a language");
    Check(!BelongsTo(L"Trip 2.srt", L"Trip.mp4"), "another video's");
    Check(!BelongsTo(L"Trip.txt", L"Trip.mp4"), "not subtitles");
    auto tracks = TracksIn(
        "  Stream #0:0(und): Video: h264 (High), yuv420p\n"
        "  Stream #0:1(eng): Audio: aac\n"
        "  Stream #0:2(eng): Subtitle: subrip (srt) (default)\n"
        "  Stream #0:3(ger): Subtitle: hdmv_pgs_subtitle\n"
        "  Stream #0:4: Subtitle: ass\n");
    Check(tracks.size() == 2 && tracks[0].number == 0 && tracks[1].number == 2,
          "tracks with text");
    Check(tracks[0].name == L"eng" && tracks[1].name.empty(), "their languages");
    printf(failed ? "%d failed\n" : "all passed\n", failed);
    return failed != 0;
}
