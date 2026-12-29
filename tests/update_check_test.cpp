// Tests src/update_check.h.
#include "../src/update_check.h"

#include <cstdio>

int failures = 0;

void Check(bool ok, const char* what) {
    printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    failures += !ok;
}

int main() {
    using namespace update;

    Check(VersionLess("3.0.0", "3.1") && VersionLess("3.9", "3.10") &&
              !VersionLess("3.1.0", "3.1") && !VersionLess("4.0", "3.99.9") &&
              !VersionLess("3.0.0", "garbage"),
          "versions of DualPane");

    FfmpegVersion v = FindFfmpegVersion(
        "ffmpeg version n8.1.4-45-gf8dfad3613-20261224 Copyright (c) "
        "2000-2026 the FFmpeg developers\nbuilt with gcc 15.2.0\n");
    Check(v.text == "n8.1.4-45-gf8dfad3613-20261224" && v.number == "8.1.4" &&
              v.date == "2026-12-24",
          "what FFmpeg says");
    Check(FindFfmpegVersion("ffmpeg.exe (n8.1-20260401)").text ==
              "n8.1-20260401",
          "a label, without later fixes");
    Check(FindFfmpegVersion("ffmpeg version 8.1-full_build-www.gyan.dev "
                            "Copyright").text.empty() &&
              FindFfmpegVersion("ffmpeg version N-118000-gabcdef0123-20261224")
                  .text.empty() &&
              FindFfmpegVersion("").text.empty() &&
              FindFfmpegVersion("n8").text.empty() &&
              FindFfmpegVersion("n8.1.4-45-gf8dfad3613-20261399").text.empty(),
          "other builds and nonsense");
    Check(FindFfmpegVersion("n8.1-20270101").day -
                  FindFfmpegVersion("n8.1-20261231").day == 1 &&
              FindFfmpegVersion("n8.1-20280301").day -
                  FindFfmpegVersion("n8.1-20280228").day == 2,
          "days between builds");

    const char* mine = "n8.1.4-45-gf8dfad3613-20261224";
    Check(FfmpegOutdated(mine, "n8.1.5-1-g0123456789-20261230"),
          "a newer version");
    Check(FfmpegOutdated("n8.9-20261224", "n8.10-20261225"), "8.9 and 8.10");
    Check(!FfmpegOutdated(mine, mine) &&
              !FfmpegOutdated(mine, "n8.1.4-50-g0123456789-20270110"),
          "a build of some days later isn't worth it");
    Check(FfmpegOutdated(mine, "n8.1.4-90-g0123456789-20270125"),
          "a build of a month later is");
    Check(!FfmpegOutdated(mine, "n8.1.3-90-g0123456789-20280101") &&
              !FfmpegOutdated(mine, "") && !FfmpegOutdated("", mine),
          "an older version, or not known");

    std::string release = R"json({"tag_name":"v3.36.0","name":"DualPane 3.36",
      "draft":false,"prerelease":false,
      "html_url":"https:\/\/github.com\/briankass\/DualPane\/releases\/tag\/v3.36.0",
      "body":"A \"quote\" \u00e9 \ud83d\ude00\n","assets":[
      {"name":"DualPane.zip","size":1,"label":"","browser_download_url":
       "https://github.com/briankass/DualPane/releases/download/v3.36.0/DualPane.zip"},
      {"name":"ffmpeg.exe","size":123,"digest":"sha256:AB12",
       "label":"ffmpeg.exe (n8.1.4-45-gf8dfad3613-20261224)","browser_download_url":
       "https://github.com/briankass/DualPane/releases/download/v3.36.0/ffmpeg.exe"},
      {"name":"DualPane.exe","size":7,"digest":"sha256:CD","label":null,
       "browser_download_url":
       "https://github.com/briankass/DualPane/releases/download/v3.36.0/DualPane.exe"}]})json";
    ReleaseInfo info;
    Check(ParseLatestRelease(release, info) && info.version == "3.36.0" &&
              info.notes == "A \"quote\" \xc3\xa9 \xf0\x9f\x98\x80\n" &&
              info.exeSize == 7 && info.exeSha256 == "cd" &&
              info.ffmpegSize == 123 && info.ffmpegSha256 == "ab12" &&
              info.ffmpegVersion == mine,
          "a release");
    std::string old = release;
    old.replace(old.find("ffmpeg.exe (n8"), 43, "");
    Check(ParseLatestRelease(old, info) && info.ffmpegVersion.empty() &&
              !info.ffmpegUrl.empty(),
          "a release that doesn't say which FFmpeg");
    std::string elsewhere = release;
    for (size_t at; (at = elsewhere.find("https://github.com/")) !=
                    std::string::npos;) {
        elsewhere.replace(at, 19, "https://example.com/");
    }
    Check(ParseLatestRelease(elsewhere, info) && info.exeUrl.empty() &&
              info.ffmpegUrl.empty(),
          "only downloads from GitHub");
    Check(!ParseLatestRelease(R"({"tag_name":"v9.0.0","draft":true})", info) &&
              !ParseLatestRelease(R"({"tag_name":"v3.2.0-beta"})", info) &&
              !ParseLatestRelease("{\"tag_name\":\"v3\"", info) &&
              !ParseLatestRelease(std::string(200, '['), info),
          "drafts, betas and broken answers");

    printf(failures ? "%d FAILED\n" : "all tests passed\n", failures);
    return failures != 0;
}
